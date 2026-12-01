#include "Draw3.HiddenWindowTest.h"
#include "Draw3.Product.h"
#include "Draw3.TouchpadNavigation.h"
#include "Draw3.Presentation.h"
#include "Draw3.PresentationState.h"
#include "Draw3.PixelDiagnosticShaders.h"
#include "Draw3.SpeedEraser.h"
#include "Draw3.FrameOverlay.h"
#include "Draw3.Win7GuardedShader.h"
#include "Draw3.ShaderCompatibility.h"

import Inkeys.Window;
import Inkeys.Drawing.Draw3.window_control;
import Inkeys.Drawing.Draw3.contact_input;
import Inkeys.Drawing.Draw3.renderer;
import Inkeys.Drawing.Draw3.graphics_initialization;
import Inkeys.Drawing.Draw3.transparent_presentation;
import Inkeys.Drawing.Draw3.pen_cursor;
import Inkeys.Drawing.Draw3.diagnostics;
import Inkeys.Drawing.Draw3.drawing_controller;
import Inkeys.Drawing.Draw3.ink_document;
import Inkeys.Drawing.Draw3.ink_prediction;
import Inkeys.Drawing.Draw3.ink_history;
import Inkeys.Drawing.Draw3.ink_history_gpu;
import Inkeys.Drawing.Draw3.dirty_region;
import Inkeys.Drawing.Draw3.paged_ink_store;
import draw3.uink_draw3_v11;
import draw3.uink_store;

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <crtdbg.h>
#include <cstring>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <exception>
#include <filesystem>
#include <fstream>
#include <json/json.h>
#include <optional>
#include <span>
#include <string>
#include <tchar.h>
#include <tpcshrd.h>
#include <thread>
#include <vector>
#include <variant>
#include <wrl/client.h>

namespace Inkeys::Drawing::Draw3
{
	namespace
	{
		using namespace std::chrono_literals;

		struct StyleContext
		{
			Inkeys::Window::Service* service = nullptr;
			std::atomic<std::uint64_t> callCount = 0;
		};

		bool ApplyDrawpadStyle(void* context, DWORD setMask, DWORD clearMask)
		{
			auto* style = static_cast<StyleContext*>(context);
			if (!style || !style->service) return false;
			style->callCount.fetch_add(1, std::memory_order_acq_rel);
			return style->service->SetExtendedStyleFlags(
				Inkeys::Window::WindowRole::Drawpad, setMask, clearMask);
		}

		void Report(const char* prefix, const char* name)
		{
			char message[256]{};
			std::snprintf(message, sizeof(message), "[Draw3Hidden] %s: %s\n", prefix, name);
			std::fputs(message, stderr);
			OutputDebugStringA(message);
		}

		bool Check(bool condition, const char* name, int& failures)
		{
			if (condition) return true;
			++failures;
			Report("FAIL", name);
			return false;
		}

		// +0x3D3/+0x3D4/+0x3D5/+0x3D6 分别由测试接触注入、鼠标 owner 握手、触控板导航启停、触控板启动占用，
		// 测试探针不能吞掉它们（吞掉触控板 Stop 会让 Host 停止等待超时并以 0xE143001D 自终止）。
		constexpr UINT kHiddenCaptureProbeMessage = WM_APP + 0x3D7u;
		static_assert(kHiddenCaptureProbeMessage != kDraw3HiddenTestContactMessage &&
			kHiddenCaptureProbeMessage != Detail::kMouseInputOwnerMessage &&
			kHiddenCaptureProbeMessage != Detail::kTouchpadNavigationMessage);
		LRESULT CALLBACK HiddenDrawpadWindowProc(HWND window, UINT message,
			WPARAM wParam, LPARAM lParam)
		{
			if (message == kHiddenCaptureProbeMessage)
			{
				if (wParam == 1) SetCapture(window);
				return GetCapture() == window ? 1 : 0;
			}
			return DrawpadMsgCallback(window, message, wParam, lParam);
		}

		// 只清理本测试新建的根，目录联接和符号链接始终作为叶子处理。
		void RemoveHiddenPersistenceRoot(const std::wstring& path)
		{
			const DWORD attributes = GetFileAttributesW(path.c_str());
			if (attributes == INVALID_FILE_ATTRIBUTES) return;
			if (!(attributes & FILE_ATTRIBUTE_DIRECTORY))
			{
				DeleteFileW(path.c_str());
				return;
			}
			if (!(attributes & FILE_ATTRIBUTE_REPARSE_POINT))
			{
				WIN32_FIND_DATAW entry{};
				const HANDLE search = FindFirstFileW((path + L"\\*").c_str(), &entry);
				if (search != INVALID_HANDLE_VALUE)
				{
					struct FindGuard { HANDLE handle; ~FindGuard() { FindClose(handle); } } guard{ search };
					do
					{
						if (wcscmp(entry.cFileName, L".") && wcscmp(entry.cFileName, L".."))
							RemoveHiddenPersistenceRoot(path + L"\\" + entry.cFileName);
					} while (FindNextFileW(search, &entry));
				}
			}
			RemoveDirectoryW(path.c_str());
		}

		struct HiddenPersistenceRoot
		{
			std::wstring path;

			bool Create(const wchar_t* prefix)
			{
				wchar_t temporary[MAX_PATH]{};
				const DWORD length = GetTempPathW(MAX_PATH, temporary);
				LARGE_INTEGER started{};
				if (!length || length >= MAX_PATH || !QueryPerformanceCounter(&started)) return false;
				auto candidate = std::wstring(temporary, length) + prefix +
					std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(started.QuadPart);
				if (!CreateDirectoryW(candidate.c_str(), nullptr)) return false;
				path = std::move(candidate);
				return true;
			}

			bool Remove()
			{
				if (path.empty()) return true;
				RemoveHiddenPersistenceRoot(path);
				const DWORD error = GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES
					? GetLastError() : ERROR_SUCCESS;
				if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return false;
				path.clear();
				return true;
			}

			~HiddenPersistenceRoot()
			{
				try { (void)Remove(); }
				catch (...) {}
			}
		};

		struct HiddenPresentationFile
		{
			std::wstring path;
			draw3::uink::UInkReadResult read;
		};

		std::optional<HiddenPresentationFile> ReadHiddenPresentationFile(
			const std::wstring& root, const Bridge::PresentationTarget& target)
		{
			// 按真实命名定位文稿目录，再用文件中的 Workspace 身份校验，拒绝重复文件。
			const PagedInkFileNaming naming{ PagedInkFileKind::Presentation,
				std::wstring(target.presentationName.begin(), target.presentationName.end()),
				draw3::uink::UInkGuid(target.key.bytes) };
			const auto example = MakePagedInkPath(root, naming, {}, naming.presentationKey);
			const auto directory = example.substr(0, example.find_last_of(L'\\'));
			const auto attributes = GetFileAttributesW(directory.c_str());
			if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
			WIN32_FIND_DATAW entry{};
			const HANDLE search = FindFirstFileW((directory + L"\\*.uink").c_str(), &entry);
			if (search == INVALID_HANDLE_VALUE) return {};
			struct FindGuard { HANDLE handle; ~FindGuard() { FindClose(handle); } } guard{ search };
			if (entry.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return {};
			const auto path = directory + L"\\" + entry.cFileName;
			if (FindNextFileW(search, &entry) || GetLastError() != ERROR_NO_MORE_FILES) return {};
			auto read = draw3::uink::ReadUInkStoreFile(path);
			if (read.status != draw3::uink::UInkReadStatus::Complete || !read.document ||
				read.summary.version != draw3::uink::kUInkVersion || !read.document->headerExtension ||
				read.document->header.guid.IsZero() || read.provenance.contentSequenceRecovered ||
				read.provenance.containsInvalidCompleteBlocks) return {};
			const auto& workspaces = read.document->headerExtension->workspaces;
			if (workspaces.size() != 1 || workspaces.front().workspaceType != 2 ||
				workspaces.front().guid.IsZero() || workspaces.front().hostId != FormatPresentationKey(target.key)) return {};
			for (const auto& canvas : read.document->canvases)
				if (canvas.workspaceGuid != workspaces.front().guid || canvas.pageGuid.IsZero())
					return {};
			return HiddenPresentationFile{ path, std::move(read) };
		}

		template <typename Predicate>
		bool WaitUntil(Predicate&& predicate, std::chrono::milliseconds timeout = 15s)
		{
			const auto deadline = std::chrono::steady_clock::now() + timeout;
			do
			{
				if (predicate()) return true;
				std::this_thread::sleep_for(10ms);
			} while (std::chrono::steady_clock::now() < deadline);
			return predicate();
		}

		Inkeys::Window::WindowSpec MakeHiddenSpec(Inkeys::Window::WindowRole role,
			const std::wstring& className, WNDPROC windowProc, int width, int height)
		{
			Inkeys::Window::WindowSpec spec;
			spec.role = role;
			spec.className = className;
			spec.title = L"Inkeys Draw3 hidden integration test";
			spec.x = -32000;
			spec.y = -32000;
			spec.width = width;
			spec.height = height;
			spec.style = WS_POPUP | WS_CLIPCHILDREN;
			spec.exStyle = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
			if (role == Inkeys::Window::WindowRole::DrawpadPresentation)
				spec.exStyle |= WS_EX_LAYERED | WS_EX_TRANSPARENT;
			else if (role != Inkeys::Window::WindowRole::Drawpad)
				spec.exStyle |= WS_EX_TRANSPARENT;
			spec.windowProc = windowProc;
			spec.visible = false;
			spec.bindMessages = false;
		return spec;
		}


		// 不启动 Host/GPU：用真实 HWND -> WindowController -> Coordinator 验证 Win32 兜底生命周期。
		LRESULT CALLBACK CompatibilityMouseWindowProc(HWND window, UINT message,
			WPARAM wParam, LPARAM lParam)
		{
			auto* controller = reinterpret_cast<WindowController*>(GetWindowLongPtrW(window, GWLP_USERDATA));
			return controller ? controller->HandleExternalMessage(window, message, wParam, lParam)
				: DefWindowProcW(window, message, wParam, lParam);
		}

		bool CheckCompatibilityMouseWindow(int& failures)
		{
			const auto beforeFailures = failures;
			ContactInputCoordinator input;
			input.EnableDiagnostics(true);
			WindowController controller;
			const std::wstring className = L"Inkeys.Draw3.Hidden.Compatibility." + std::to_wstring(GetCurrentProcessId());
			WNDCLASSEXW windowClass{};
			windowClass.cbSize = sizeof(windowClass);
			windowClass.hInstance = GetModuleHandleW(nullptr);
			windowClass.lpszClassName = className.c_str();
			windowClass.lpfnWndProc = CompatibilityMouseWindowProc;
			const ATOM atom = RegisterClassExW(&windowClass);
			if (!Check(atom != 0, "compatibility mouse registers hidden fixture", failures)) return false;
			const HWND window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
				className.c_str(), L"Inkeys hidden compatibility mouse", WS_POPUP,
				-32000, -32000, 320, 240, nullptr, nullptr, windowClass.hInstance, nullptr);
			struct Cleanup
			{
				WindowController& controller;
				HWND window;
				const WNDCLASSEXW& windowClass;
				~Cleanup()
				{
					(void)controller.SetMouseCompatibilityEnabled(false);
					controller.DetachExternal();
					if (window) { SetWindowLongPtrW(window, GWLP_USERDATA, 0); DestroyWindow(window); }
					UnregisterClassW(windowClass.lpszClassName, windowClass.hInstance);
				}
			} cleanup{ controller, window, windowClass };
			if (!Check(window && !IsWindowVisible(window) && controller.AttachExternal(window),
				"compatibility fixture attaches a hidden non-activating HWND", failures)) return false;
			SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&controller));
			controller.SetInputCoordinator(&input);
			if (!Check(controller.SetMouseCompatibilityEnabled(true),
				"compatibility producer starts on its HWND owner", failures)) return false;
			// GetMessageTime 是生产路径的旧代次屏障；使用新排队消息，不伪造时间或调用私有处理函数。
			const auto waitForInputTick = [&]()
			{
				const DWORD started = GetTickCount();
				const auto tickDeadline = std::chrono::steady_clock::now() + 1s;
				while (GetTickCount() == started && std::chrono::steady_clock::now() < tickDeadline)
					std::this_thread::sleep_for(1ms);
				return Check(GetTickCount() != started, "compatibility fixture obtains a new message-time generation", failures);
			};
			if (!waitForInputTick()) return false;
			const auto deadline = std::chrono::steady_clock::now() + 20s;
			const auto dispatch = [&](UINT message, WPARAM buttons, LPARAM position)
			{
				if (std::chrono::steady_clock::now() >= deadline || !PostMessageW(window, message, buttons, position))
					return Check(false, "compatibility message post stays within hard timeout", failures);
				MSG queued{};
				const auto limit = std::chrono::steady_clock::now() + 1s;
				do
				{
					if (PeekMessageW(&queued, window, 0, 0, PM_REMOVE))
					{
						DispatchMessageW(&queued);
						if (queued.message == message) return true;
					}
					else std::this_thread::sleep_for(1ms);
				} while (std::chrono::steady_clock::now() < limit && std::chrono::steady_clock::now() < deadline);
				return Check(false, "compatibility posted message reaches real window procedure", failures);
			};
			const auto takeDown = [&]()
			{
				ContactRecord* record = nullptr;
				for (unsigned n = 0; n < 64 && input.TryDequeue(record); ++n)
				{
					if (record) return ContactHandle{ record, record->Generation() };
					input.AcknowledgeControlWake();
				}
				return ContactHandle{};
			};
			const auto phaseAt = [&](ContactHandle handle, ContactPhase phase, float x, float y)
			{
				ContactSnapshot snapshot;
				return handle && input.TryReadSnapshot(handle, snapshot) && snapshot.phase == phase
					&& snapshot.position.x == x && snapshot.position.y == y;
			};
			const auto releaseUnexpected = [&](ContactHandle handle)
			{
				if (!handle) return;
				SendMessageW(window, WM_CANCELMODE, 0, 0);
				input.Recycle(handle);
			};
			// 清掉启动时真实按键的隔离位；不查询前台、不产生系统输入。
			dispatch(WM_LBUTTONUP, 0, MAKELPARAM(20, 30));
			dispatch(WM_RBUTTONUP, 0, MAKELPARAM(20, 30));
			controller.SetCanvasPanWorkspace(true);
			controller.SetSelectionMode(false);
			controller.SetSelectionMode(true);
			Check(controller.CanvasPanMode(), "confirmed whiteboard Selection immediately derives the pan gate", failures);
			// 实际 WM_LBUTTONDOWN 来自客户区；捕获后的拖动可越界，仍须只产生一次终态。
			const auto dragTerminals = input.DiagnosticsSnapshot().terminalPublished;
			dispatch(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 30));
			auto contact = takeDown();
			Check(phaseAt(contact, ContactPhase::Down, 20, 30) && GetCapture() == window,
				"first Down after Move switch is accepted and captures without a publish frame", failures);
			dispatch(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(74, 91));
			Check(phaseAt(contact, ContactPhase::Move, 74, 91), "real WM_MOUSEMOVE preserves client pixel coordinates", failures);
			dispatch(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(-12, 260));
			Check(phaseAt(contact, ContactPhase::Move, -12, 260) && GetCapture() == window,
				"captured drag leaving the client keeps signed pixel coordinates", failures);
			dispatch(WM_LBUTTONUP, 0, MAKELPARAM(-10, 262));
			Check(phaseAt(contact, ContactPhase::Up, -10, 262) && GetCapture() != window &&
				input.DiagnosticsSnapshot().terminalPublished == dragTerminals + 1,
				"real button Up closes captured outside drag exactly once", failures);
			dispatch(WM_LBUTTONUP, 0, MAKELPARAM(-10, 262));
			Check(input.DiagnosticsSnapshot().terminalPublished == dragTerminals + 1,
				"duplicate outside Up does not publish another terminal", failures);
			if (contact) input.Recycle(contact);

			for (const UINT cancel : { WM_CAPTURECHANGED, WM_CANCELMODE, WM_KILLFOCUS, WM_SHOWWINDOW, WM_WINDOWPOSCHANGED })
			{
				dispatch(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(35, 45));
				contact = takeDown();
				Check(phaseAt(contact, ContactPhase::Down, 35, 45), "each cancellation starts with a fresh owner", failures);
				const auto terminals = input.DiagnosticsSnapshot().terminalPublished;
				WINDOWPOS position{}; position.hwnd = window; position.flags = SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE;
				// 隐藏窗无法再次产生真实 Hide 边沿；发送真实窗口通知验证相同生产取消分支。
				SendMessageW(window, cancel, 0, cancel == WM_WINDOWPOSCHANGED ? reinterpret_cast<LPARAM>(&position) : 0);
				Check(phaseAt(contact, ContactPhase::Cancelled, 35, 45) && GetCapture() != window,
					"capture/focus/cancel/hide notification cancels and releases ownership", failures);
				SendMessageW(window, cancel, 0, cancel == WM_WINDOWPOSCHANGED ? reinterpret_cast<LPARAM>(&position) : 0);
				dispatch(WM_LBUTTONUP, 0, MAKELPARAM(35, 45));
				Check(input.DiagnosticsSnapshot().terminalPublished == terminals + 1,
					"duplicate cancel and late Up publish exactly one Cancelled terminal", failures);
				if (contact) input.Recycle(contact);
			}
			for (int n = 0; n < 3; ++n)
			{
				dispatch(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40 + n, 50));
				contact = takeDown();
				dispatch(WM_LBUTTONUP, 0, MAKELPARAM(40 + n, 50));
				Check(phaseAt(contact, ContactPhase::Up, static_cast<float>(40 + n), 50),
					"rapid Down Up Down retains independent terminal routes", failures);
				if (contact) input.Recycle(contact);
			}
			for (const auto workspace : { Bridge::Workspace::Desktop, Bridge::Workspace::Presentation })
			{
				controller.SetCanvasPanWorkspace(workspace == Bridge::Workspace::Whiteboard);
				dispatch(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(30, 40));
				contact = takeDown();
				Check(!contact && !controller.CanvasPanMode(), "Desktop and PPT Selection isolate real mouse Down", failures);
				releaseUnexpected(contact);
				dispatch(WM_LBUTTONUP, 0, MAKELPARAM(30, 40));
			}
			controller.SetCanvasPanWorkspace(true);
			for (const UINT ignored : { WM_MBUTTONDOWN, WM_MBUTTONUP, WM_MOUSEWHEEL, WM_MOUSEHWHEEL, WM_LBUTTONDBLCLK, WM_RBUTTONDBLCLK })
			{
				dispatch(ignored, 0, MAKELPARAM(30, 40));
				contact = takeDown();
				Check(!contact, "middle wheel and double-click never create compatibility contacts", failures);
				releaseUnexpected(contact);
			}
			// 右键 mailbox 有独立设备类型；是否平移由 Controller 决定，不能把 MouseRight 当成左键。
			dispatch(WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(30, 40));
			contact = takeDown();
			Check(contact && contact.record->DeviceType() == InputDeviceType::MouseRight,
				"right button is tagged MouseRight rather than contaminating MouseLeft", failures);
			dispatch(WM_RBUTTONUP, 0, MAKELPARAM(30, 40));
			if (contact) input.Recycle(contact);
			// Win32 兜底沿用既有单点鼠标降级，不区分笔提升来源；RTS 的 Pen 隔离不适用于此路径。
			// 在 owner 同线程设置 promoted 签名后 SendMessage，不使用 SendInput 或修改系统笔状态。
			const LPARAM previousExtra = SetMessageExtraInfo(static_cast<LPARAM>(0xFF515700u));
			SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(30, 40));
			SetMessageExtraInfo(previousExtra);
			contact = takeDown();
			Check(phaseAt(contact, ContactPhase::Down, 30, 40) &&
				contact.record->DeviceType() == InputDeviceType::MouseLeft && GetCapture() == window,
				"pen-promoted Down retains the existing single-point MouseLeft fallback", failures);
			const auto promotedTerminals = input.DiagnosticsSnapshot().terminalPublished;
			dispatch(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(60, 70));
			Check(phaseAt(contact, ContactPhase::Move, 60, 70),
				"pen-promoted fallback contact follows the compatibility mouse stream", failures);
			dispatch(WM_LBUTTONUP, 0, MAKELPARAM(60, 70));
			Check(phaseAt(contact, ContactPhase::Up, 60, 70) && GetCapture() != window &&
				input.DiagnosticsSnapshot().terminalPublished == promotedTerminals + 1,
				"pen-promoted fallback contact ends with one mouse terminal", failures);
			if (contact) input.Recycle(contact);
			// ResetWorkspace 的生产等价入口：结束白板确认后 Selection 恢复隔离。
			controller.SetCanvasPanWorkspace(false);
			dispatch(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(30, 40));
			contact = takeDown();
			Check(!contact && !controller.CanvasPanMode(), "leaving whiteboard restores mouse Selection isolation", failures);
			releaseUnexpected(contact);
			dispatch(WM_LBUTTONUP, 0, MAKELPARAM(30, 40));
			Check(input.DiagnosticsSnapshot().occupiedSlots == 0 && GetCapture() != window && !IsWindowVisible(window),
				"compatibility fixture ends without slots capture or visible UI", failures);
			if (!Check(controller.SetMouseCompatibilityEnabled(false), "stop mouse before Pointer start", failures)) return false;
			if (controller.StartPointerInput())
			{
				if (!waitForInputTick()) return false;
				controller.SetSelectionMode(false);
				dispatch(WM_LBUTTONUP, 0, MAKELPARAM(30, 40));
				// 使用同一个提升签名对照前面的纯鼠标用例；此时不应生成接触。
				const auto extra = SetMessageExtraInfo(static_cast<LPARAM>(0xFF515700u));
				SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(30, 40));
				SetMessageExtraInfo(extra);
				contact = takeDown();
				Check(!contact, "Pointer mode rejects promoted mouse Down", failures);
				releaseUnexpected(contact);
				dispatch(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(30, 40));
				contact = takeDown();
				Check(phaseAt(contact, ContactPhase::Down, 30, 40), "Pointer mode accepts ordinary mouse Down", failures);
				const auto terminals = input.DiagnosticsSnapshot().terminalPublished;
				Check(controller.StopPointerInput() && phaseAt(contact, ContactPhase::Cancelled, 30, 40) &&
					input.DiagnosticsSnapshot().terminalPublished == terminals + 1,
					"Pointer stop closes its companion mouse contact once", failures);
				if (contact) input.Recycle(contact);
			}
			else Report("SKIP", "Pointer mouse coexistence: backend could not initialize");
			return failures == beforeFailures;
		}


		struct HiddenViewportObservation
		{
			std::atomic<std::uint64_t> coordinates = 0;
			std::atomic<std::uint64_t> publications = 0;
			std::atomic_bool moving = false;
			static void Observe(void* context, const WhiteboardViewportSample& sample) noexcept
			{
				auto& value = *static_cast<HiddenViewportObservation*>(context);
				value.coordinates.store(static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(sample.x)) |
					(static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(sample.y)) << 32), std::memory_order_release);
				value.moving.store(sample.active && sample.moving, std::memory_order_release);
				value.publications.fetch_add(1, std::memory_order_release);
			}
		};

		bool CheckHiddenControllerMousePan(HWND drawpad, HiddenViewportObservation& viewport,
			int& failures)
		{
			// Pointer 和纯鼠标模式都使用真实的 WM_MOUSE 生产者。
			const auto inputMode = ProductHost().RuntimeSnapshot().inputMode;
			if (inputMode != HostInputMode::Win32Mouse && inputMode != HostInputMode::Pointer)
			{
				Report("SKIP", "real-controller WM_MOUSE pan: Win32 mouse producer is inactive");
				return true;
			}
			if constexpr (!kWhiteboardPatternOwnedByFreeze)
			{
				Report("SKIP", "real-controller WM_MOUSE pan: Draw3 owner does not publish an observable viewport callback");
				return true;
			}
			const int beforeFailures = failures;
			auto drawing = ProductHost().ProductBridge().Snapshot();
			if (!Check(!drawing.selectionMode, "controller mouse smoke starts from drawing mode", failures)) return false;
			auto move = drawing;
			move.selectionMode = true;
			PublishProductState(move);
			if (!Check(WaitUntil([]
			{
				const auto state = ProductHost().RuntimeSnapshot();
				return state.workspace == Bridge::Workspace::Whiteboard && state.selectionMode && state.presentationInputReady;
			}, 5s), "real controller confirms hidden whiteboard Move admission", failures))
			{
				PublishProductState(drawing);
				return false;
			}
			Check(!IsWindowVisible(drawpad), "controller mouse smoke keeps Drawpad hidden", failures);
			const auto post = [&](UINT message, WPARAM buttons, int x, int y)
			{
				return PostMessageW(drawpad, message, buttons, MAKELPARAM(x, y)) != FALSE;
			};
			// 真实按键状态只在后端 Start 时锁存；Up 清理该启动隔离，不依赖前台状态。
			post(WM_LBUTTONUP, 0, 40, 50);
			post(WM_RBUTTONUP, 0, 40, 50);
			const auto beforeRight = ProductHost().RuntimeSnapshot();
			const auto rightPosition = viewport.coordinates.load(std::memory_order_acquire);
			Check(post(WM_RBUTTONDOWN, MK_RBUTTON, 40, 50) && post(WM_MOUSEMOVE, MK_RBUTTON, 90, 80) &&
				post(WM_RBUTTONUP, 0, 90, 80), "post real-controller right-button isolation sequence", failures);
			Check(WaitUntil([beforeRight]
			{
				return ProductHost().RuntimeSnapshot().inputRecycled > beforeRight.inputRecycled;
			}, 5s) && viewport.coordinates.load(std::memory_order_acquire) == rightPosition,
				"controller recycles MouseRight without changing the viewport", failures);
			const auto beforeDown = ProductHost().RuntimeSnapshot();
			const auto beforePosition = viewport.coordinates.load(std::memory_order_acquire);
			Check(post(WM_LBUTTONDOWN, MK_LBUTTON, 40, 50), "post real WM_LBUTTONDOWN to hidden controller", failures);
			Check(WaitUntil([&]
			{
				return ProductHost().RuntimeSnapshot().inputDownPublished > beforeDown.inputDownPublished &&
					viewport.moving.load(std::memory_order_acquire);
			}, 5s), "controller consumes compatibility Down before the first Move", failures);
			Check(post(WM_MOUSEMOVE, MK_LBUTTON, 104, 86), "post real WM_MOUSEMOVE to hidden controller", failures);
			Check(WaitUntil([&]
			{
				return viewport.publications.load(std::memory_order_acquire) != 0 &&
					viewport.coordinates.load(std::memory_order_acquire) != beforePosition;
			}, 5s), "real controller mouse drag changes the page viewport callback", failures);
			// 保持按键切换模式，窗口仍应把旧触点的 Move/Up 送给平移。
			PublishProductState(drawing);
			Check(WaitUntil([] { return !ProductHost().RuntimeSnapshot().selectionMode; }, 5s),
				"real controller applies drawing mode during a mouse pan", failures);
			const auto beforeHeldMove = viewport.coordinates.load(std::memory_order_acquire);
			Check(post(WM_MOUSEMOVE, MK_LBUTTON, 140, 100) && WaitUntil([&]
			{
				return viewport.moving.load(std::memory_order_acquire) &&
					viewport.coordinates.load(std::memory_order_acquire) != beforeHeldMove;
			}, 5s), "held mouse keeps moving the whiteboard after the mode switch", failures);
			Check(post(WM_LBUTTONUP, 0, 140, 100), "post real WM_LBUTTONUP to hidden controller", failures);
			const bool settled = Check(WaitUntil([&]
			{
				return ProductHost().RuntimeSnapshot().inputTerminalPublished > beforeDown.inputTerminalPublished &&
					!viewport.moving.load(std::memory_order_acquire);
			}, 5s), "controller mouse pan settles after its real terminal", failures);
			if (settled)
			{
				const auto stopped = viewport.coordinates.load(std::memory_order_acquire);
				post(WM_MOUSEMOVE, MK_LBUTTON, 170, 120);
				bool stable = true;
				const auto deadline = std::chrono::steady_clock::now() + 150ms;
				do
				{
					stable &= viewport.coordinates.load(std::memory_order_acquire) == stopped;
					std::this_thread::sleep_for(5ms);
				} while (std::chrono::steady_clock::now() < deadline);
				Check(stable, "orphan Move after the real terminal produces no further viewport movement", failures);
			}
			post(WM_LBUTTONUP, 0, 170, 120);
			Check(!IsWindowVisible(drawpad), "controller mouse smoke finishes without visible UI", failures);
			return failures == beforeFailures;
		}

		bool CheckPresentationStyle(HWND drawpad, HostPresentationMode mode, int& failures)
		{
			const auto style = static_cast<DWORD>(GetWindowLongPtrW(drawpad, GWL_EXSTYLE));
			bool correctModeStyle = false;
			switch (mode)
			{
			case HostPresentationMode::DirectCompositionVisualTree:
				correctModeStyle = (style & WS_EX_NOREDIRECTIONBITMAP) != 0 &&
					(style & WS_EX_LAYERED) == 0;
				break;
			case HostPresentationMode::DwmBlurBehind:
				correctModeStyle = (style & (WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED)) == 0;
				break;
			case HostPresentationMode::UlwDirtyRect:
				correctModeStyle = (style & WS_EX_LAYERED) != 0 &&
					(style & WS_EX_NOREDIRECTIONBITMAP) == 0;
				break;
			default:
				break;
			}
			Check(correctModeStyle, "presenter mode style contract", failures);
			return Check((style & (WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)) ==
				(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW) &&
				(style & WS_EX_TRANSPARENT) == 0 &&
				(style & WS_EX_TOPMOST) == 0,
				"primary Drawpad has no click-through style", failures) && correctModeStyle;
		}

		bool CheckPresentationWindowStyle(HWND presentation, int& failures)
		{
			const auto style = static_cast<DWORD>(GetWindowLongPtrW(
				presentation, GWL_EXSTYLE));
			return Check((style & (WS_EX_LAYERED | WS_EX_TRANSPARENT |
				WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)) ==
				(WS_EX_LAYERED | WS_EX_TRANSPARENT |
					WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW),
				"selection ULW window has fixed click-through style", failures);
		}


		bool CheckSizeBoundaryFile(const SpeedEraser::Diagnostics& diagnostic, const std::wstring& root)
		{
			using namespace draw3::uink;
			const auto file = CreateUInkGuid();
			const auto page = CreateUInkGuid();
			if (!file || !page || !diagnostic.resumedWithAnchor || root.empty()) return false;
			Draw3UInkCanvasSnapshot canvas;
			canvas.pageGuid = *page;
			canvas.pageNumber = 1;
			Draw3UInkStrokeSnapshot stroke;
			stroke.style.kind = Draw3UInkStrokeKind::Eraser;
			for (size_t i = 0; i < 3; ++i)
				stroke.points.push_back({ diagnostic.boundaryPoints[i * 3],
					diagnostic.boundaryPoints[i * 3 + 1], diagnostic.boundaryPoints[i * 3 + 2] });
			canvas.strokes.push_back(stroke);
			const auto header = MakeDraw3UInkV11FileHeader(*file);
			const auto exported = ExportDraw3PageToUInkV11(canvas);
			if (header.status != Draw3UInkExportStatus::Success || !exported.canvas) return false;
			const auto id = FormatUInkGuid(*file);
			const auto path = root + L"\\eraser-size-boundary-" + std::wstring(id.begin(), id.end()) + L".uink";
			const auto saved = PublishUInkSnapshotFile(path, header.header, header.headerExtension, *exported.canvas);
			if (!saved.success) return false;
			const auto read = ReadUInkStoreFile(saved.publishedPath);
			if (read.status != UInkReadStatus::Complete || !read.document ||
				read.summary.version != kUInkVersion || read.document->canvases.size() != 1 ||
				read.document->canvases.front().pageGuid != *page) return false;
			const auto imported = ImportUInkV11Page(read.document->canvases.front());
			if (!imported.page || imported.page->strokes.size() != 1) return false;
			const auto& restored = imported.page->strokes.front().points;
			if (restored.size() != 3) return false;
			// 尺寸切换在同一点产生新宽度。1.1 往返必须保留这两个点及尾段尺寸。
			for (size_t i = 0; i < 3; ++i)
				if (std::abs(restored[i].x - stroke.points[i].x) > 0.001f ||
					std::abs(restored[i].y - stroke.points[i].y) > 0.001f ||
					std::abs(restored[i].width - stroke.points[i].width) > 0.001f) return false;
			return restored[0].x == restored[1].x && restored[0].y == restored[1].y &&
				restored[0].width > restored[1].width && restored[2].width <= diagnostic.dpiX / 96 * 36;
		}

		bool CheckPenDwellAndResume(HWND drawpad, int& failures)
		{
			Bridge::ProductState penState;
			penState.workspace = Bridge::Workspace::Whiteboard;
			penState.tool = Bridge::Tool::Pen;
			penState.selectionMode = false;
			penState.widthDip = 8.0f;
			// 前一用例可能已处于白板绘制态；先经过可观察的选择态，避免旧工具尚未被消费就注入 Down。
			auto selectionState = penState;
			selectionState.selectionMode = true;
			PublishProductState(selectionState);
			bool succeeded = Check(WaitUntil([]
			{
				const auto state = ProductHost().RuntimeSnapshot();
				return state.selectionMode && state.workspace == Bridge::Workspace::Whiteboard;
			}), "pen dwell selection handoff", failures);
			PublishProductState(penState);
			succeeded &= Check(WaitUntil([]
			{
				const auto state = ProductHost().RuntimeSnapshot();
				return !state.selectionMode && state.workspace == Bridge::Workspace::Whiteboard;
			}), "pen dwell test uses the drawing workspace", failures);
			if (!succeeded) return false;
			const auto post = [&](HiddenTestContactPhase phase, int x, int y)
			{
				return PostMessageW(drawpad, kDraw3HiddenTestContactMessage,
					static_cast<WPARAM>(phase) | kHiddenTestMouseFlag, MAKELPARAM(x, y)) != FALSE;
			};
			const auto beforeDown = ProductHost().RuntimeSnapshot().pen;
			succeeded &= Check(post(HiddenTestContactPhase::Down, 60, 150),
				"post pen dwell Down", failures);
			if (!Check(WaitUntil([beforeDown]
			{
				const auto pen = ProductHost().RuntimeSnapshot().pen;
				return pen.active && pen.strokeId != beforeDown.strokeId && pen.realPointCount > 0;
			}), "drawing thread consumes pen dwell Down", failures)) return false;
			const auto strokeId = ProductHost().RuntimeSnapshot().pen.strokeId;
			bool sawTaper = false;
			int x = 60;
			int y = 150;
			const auto moveAndWait = [&](int nextX, int nextY)
			{
				const auto before = ProductHost().RuntimeSnapshot().pen.inputSequence;
				if (!post(HiddenTestContactPhase::Move, nextX, nextY)) return false;
				// 等待消费序号，而非生产计数，确保每个稀疏点经过真实帧循环。
				return WaitUntil([before, strokeId]
				{
					const auto pen = ProductHost().RuntimeSnapshot().pen;
					return pen.active && pen.strokeId == strokeId && pen.inputSequence > before;
				}, 2s);
			};
			for (int n = 0; n < 20; ++n)
			{
				std::this_thread::sleep_for(16ms);
				++x;
				if (n % 4 == 0) ++y;
				succeeded &= Check(moveAndWait(x, y), "consume each 1px pen Move", failures);
				const auto pen = ProductHost().RuntimeSnapshot().pen;
				sawTaper |= pen.baseRadius > 0.0f && pen.tipRadius < pen.baseRadius - 0.02f;
			}
			succeeded &= Check(sawTaper, "moving pen has a visible simulated tip", failures);
			const auto waitForDwell = [&]
			{
				return WaitUntil([strokeId]
				{
					const auto pen = ProductHost().RuntimeSnapshot().pen;
					return pen.active && pen.strokeId == strokeId && pen.frozen &&
						pen.endpointError <= 0.05f && pen.baseRadius > 0.0f &&
						std::abs(pen.tipRadius - pen.baseRadius) <= 0.02f;
				}, 2s);
			};
			succeeded &= Check(waitForDwell(),
				"stopped pen reaches endpoint and loses its tip before freezing", failures);
			const auto frozen = ProductHost().RuntimeSnapshot().pen;
			bool bounded = true;
			for (int n = 0; n < 30; ++n)
			{
				std::this_thread::sleep_for(10ms);
				const auto held = ProductHost().RuntimeSnapshot().pen;
				bounded &= held.active && held.frozen && held.modelUpdateCount == frozen.modelUpdateCount &&
					held.realPointCount == frozen.realPointCount && held.l0PointCount == frozen.l0PointCount &&
					held.committedRealIndex == frozen.committedRealIndex &&
					std::abs(held.tipRadius - frozen.tipRadius) <= 0.02f;
			}
			succeeded &= Check(bounded, "frozen pen model and real/L0/L1 counts remain fixed", failures);
			// 依次向右、向左、向下：明确覆盖同向、180 度反向和 90 度转向。
			for (int direction = 0; direction < 3; ++direction)
			{
				bool unlocked = false;
				bool sawModeledLag = false;
				for (int n = 0; n < 12; ++n)
				{
					std::this_thread::sleep_for(16ms);
					if (direction == 2) ++y;
					else x += direction == 1 ? -1 : 1;
					succeeded &= Check(moveAndWait(x, y), "consume resumed pen Move", failures);
					const auto pen = ProductHost().RuntimeSnapshot().pen;
					unlocked |= !pen.recovering && !pen.frozen;
					sawModeledLag |= pen.endpointError > 0.05f;
					succeeded &= Check(std::isfinite(pen.tipRadius) && pen.tipRadius > 0.0f &&
						pen.tipRadius <= pen.baseRadius + 0.02f,
						"resumed visible tip remains bounded by its base radius", failures);
				}
				succeeded &= Check(unlocked && sawModeledLag,
					"resumed pen unlocks and follows model output instead of pinning every raw point", failures);
				succeeded &= Check(waitForDwell(), "resumed pen settles and fades again", failures);
			}
			const auto beforeUp = ProductHost().RuntimeSnapshot().pen;
			succeeded &= Check(post(HiddenTestContactPhase::Up, x, y), "post same-position pen Up", failures);
			succeeded &= Check(WaitUntil([strokeId]
			{
				const auto pen = ProductHost().RuntimeSnapshot().pen;
				return pen.strokeId == strokeId && !pen.active;
			}, 2s), "drawing thread publishes completed pen geometry", failures);
			const auto completed = ProductHost().RuntimeSnapshot().pen;
			succeeded &= Check(completed.endpointError <= 0.05f &&
				std::abs(completed.tipRadius - beforeUp.tipRadius) <= 0.02f &&
				std::abs(completed.baseRadius - beforeUp.baseRadius) <= 0.02f &&
				completed.realPointCount == beforeUp.realPointCount,
				"same-position Up preserves settled endpoint, radius and point count", failures);
			std::fprintf(stderr, "[PenDwell] stroke=%llu updates=%llu real=%zu L0=%zu L1=%zu endpoint=%g tip=%g base=%g\n",
				static_cast<unsigned long long>(completed.strokeId),
				static_cast<unsigned long long>(completed.modelUpdateCount), completed.realPointCount,
				completed.l0PointCount, completed.committedRealIndex, completed.endpointError,
				completed.tipRadius, completed.baseRadius);
			return succeeded;
		}

		bool CheckPenPhysicalRelease(HWND drawpad, int& failures)
		{
			bool succeeded = true;
			for (const WPARAM device : { kHiddenTestMouseFlag, kHiddenTestTouchFlag,
				kHiddenTestIntegratedPenFlag, kHiddenTestIntegratedPenFlag | kHiddenTestNoPressureFlag })
			for (int scenario = 0; scenario < 3; ++scenario)
			{
				const auto post = [&](HiddenTestContactPhase phase, int x, WPARAM extra = 0)
				{
					return PostMessageW(drawpad, kDraw3HiddenTestContactMessage,
						static_cast<WPARAM>(phase) | device | extra, MAKELPARAM(x, 180)) != FALSE;
				};
				const auto oldId = ProductHost().RuntimeSnapshot().pen.strokeId;
				succeeded &= Check(post(HiddenTestContactPhase::Down, 40), "release test Down", failures);
				if (!Check(WaitUntil([oldId]
				{
					const auto p = ProductHost().RuntimeSnapshot().pen;
					return p.active && p.strokeId != oldId;
				}, 2s), "release Down consumed", failures)) return false;
				const auto id = ProductHost().RuntimeSnapshot().pen.strokeId;
				int x = 40;
				for (int n = 0; n < 10; ++n)
				{
					const auto sequence = ProductHost().RuntimeSnapshot().pen.inputSequence;
					x += 12;
					succeeded &= Check(post(HiddenTestContactPhase::Move, x), "release Move", failures);
					succeeded &= Check(WaitUntil([id, sequence]
					{
						const auto p = ProductHost().RuntimeSnapshot().pen;
						return p.strokeId == id && p.inputSequence > sequence;
					}, 2s), "release Move consumed", failures);
				}
				if (scenario == 1)
					succeeded &= Check(WaitUntil([id]
					{
						const auto p = ProductHost().RuntimeSnapshot().pen;
						return p.strokeId == id && p.frozen;
					}, 2s), "held release settles before Up", failures);
				if (scenario == 2) std::this_thread::sleep_for(40ms);
				if (scenario == 0) x += 12; // 明确仍在运动的 Up，不能把调度等待误当成快速抬笔。
				succeeded &= Check(post(HiddenTestContactPhase::Up, x,
					scenario == 2 ? kHiddenTestDelayedUpFlag : 0), "release Up", failures);
				succeeded &= Check(WaitUntil([id]
				{
					const auto p = ProductHost().RuntimeSnapshot().pen;
					return p.strokeId == id && p.terminalLocked;
				}, 2s), "physical Up locks display time", failures);
				const auto released = ProductHost().RuntimeSnapshot().pen;
				if (device == kHiddenTestTouchFlag && scenario == 0)
					succeeded &= Check(released.active && released.awaitingReconnect,
						"fast Touch release observes actual pending candidate before completion", failures);
				// C2.4：运动中抬笔（scenario 0）不钉到真实抬笔点，断触等待期的追赶段也不进 realPoints，
				// 只有停住后的抬笔保留精确端点；物理 Up 锁定显示时间对所有场景成立。
				succeeded &= Check(released.displayTime == released.physicalUpTime &&
					(scenario == 0 || released.endpointError <= 0.05f),
					"release time is authoritative and settled release keeps the raw endpoint", failures);
				succeeded &= Check(WaitUntil([id]
				{
					const auto p = ProductHost().RuntimeSnapshot().pen;
					return p.strokeId == id && !p.active;
				}, 2s), "release candidate eventually completes", failures);
				const auto complete = ProductHost().RuntimeSnapshot().pen;
				succeeded &= Check(complete.displayTime == released.displayTime &&
					std::abs(complete.tipRadius - released.tipRadius) <= 0.02f,
					"reconnect timeout does not age released tip", failures);
				if (scenario == 1)
					succeeded &= Check(std::abs(complete.tipRadius - complete.baseRadius) <= 0.02f,
						"held release cannot create a new fine tip", failures);
				if (scenario == 0 && device != kHiddenTestIntegratedPenFlag)
					succeeded &= Check(complete.tipRadius < complete.baseRadius - 0.02f,
						"fast simulated release retains a fine tip", failures);
				succeeded &= Check(complete.acceptedTailCount > 0 &&
					complete.rawUp[0] == static_cast<float>(x),
					"release trace records accepted tail and physical endpoint", failures);
				std::fprintf(stderr, "[PenRelease] device=%u scenario=%d time=%g tip=%g base=%g model=%zu accepted=%zu\n",
					complete.deviceType, scenario, complete.displayTime, complete.tipRadius,
					complete.baseRadius, complete.modelTailCount, complete.acceptedTailCount);
			}

			// 同一真实 Touch mailbox 成功续接后必须解除上一物理 Up 的显示锁。
			const auto postTouch = [&](HiddenTestContactPhase phase, int x)
			{
				return SendMessageW(drawpad, kDraw3HiddenTestContactMessage,
					static_cast<WPARAM>(phase) | kHiddenTestTouchFlag, MAKELPARAM(x, 210)) == 0;
			};
			const auto oldId = ProductHost().RuntimeSnapshot().pen.strokeId;
			postTouch(HiddenTestContactPhase::Down, 40);
			if (!Check(WaitUntil([oldId]
			{
				const auto p = ProductHost().RuntimeSnapshot().pen;
				return p.active && p.strokeId != oldId;
			}, 2s), "reconnect test Down consumed", failures)) return false;
			const auto id = ProductHost().RuntimeSnapshot().pen.strokeId;
			// 同位重触的预测落点误差约为“速度 × Up 到重触的间隔”（Kalman 预测还会放大），门禁容限约 4px + 35%；
			// 轮询等待候选会让间隔达到一两帧，所以按帧节奏每步 2px（约 125px/s），最坏间隔下仍能稳定续接。
			int x = 40;
			for (int n = 0; n < 10; ++n)
			{
				const auto sequence = ProductHost().RuntimeSnapshot().pen.inputSequence;
				std::this_thread::sleep_for(16ms);
				x += 2;
				postTouch(HiddenTestContactPhase::Move, x);
				succeeded &= Check(WaitUntil([sequence]
				{ return ProductHost().RuntimeSnapshot().pen.inputSequence > sequence; }, 2s),
					"reconnect test Move consumed", failures);
			}
			postTouch(HiddenTestContactPhase::Up, x);
			succeeded &= Check(WaitUntil([id]
			{
				const auto p = ProductHost().RuntimeSnapshot().pen;
				return p.strokeId == id && p.awaitingReconnect && p.terminalLocked;
			}, 50ms), "Touch Up enters locked reconnect candidate", failures);
			// 真实同位重触走原预测落点门禁，不把 raw 速度外推当成冻结预测轨迹。
			succeeded &= Check(postTouch(HiddenTestContactPhase::Down, x),
				"same-position recontact enters the real mailbox", failures);
			succeeded &= Check(WaitUntil([id]
			{
				const auto p = ProductHost().RuntimeSnapshot().pen;
				return p.strokeId == id && p.active && !p.awaitingReconnect && !p.terminalLocked;
			}, 1s), "successful Touch reconnect clears physical Up lock", failures);
			const auto resumedSequence = ProductHost().RuntimeSnapshot().pen.inputSequence;
			succeeded &= Check(postTouch(HiddenTestContactPhase::Move, x + 12),
				"reconnected Touch publishes real movement", failures);
			succeeded &= Check(WaitUntil([id, resumedSequence]
			{
				const auto p = ProductHost().RuntimeSnapshot().pen;
				return p.strokeId == id && p.active && !p.terminalLocked &&
					p.inputSequence > resumedSequence;
			}, 2s), "reconnected Touch continues on the same unlocked stroke", failures);
			postTouch(HiddenTestContactPhase::Up, x + 12);
			succeeded &= Check(WaitUntil([]
			{ return !ProductHost().RuntimeSnapshot().pen.active; }, 2s), "reconnected Touch completes", failures);
			return succeeded;
		}

		bool CheckPresentationRequestBalance(int& failures)
		{
			const auto saved = ProductHost().HiddenPersistenceSnapshot();
			if (!Check(saved.has_value(), "PPT persistence accounting available after stop", failures)) return false;
			bool succeeded = Check(saved->presentationOutstanding == 0,
				"no accepted PPT request remains outstanding after stop", failures);
			succeeded &= Check(saved->presentationUnmatchedTerminals == 0,
				"no unmatched PPT terminal after stop", failures);
			succeeded &= Check(saved->presentationAccepted == saved->presentationCommitted + saved->presentationLoaded +
				saved->presentationMerged + saved->presentationFailed + saved->presentationCanceled,
				"accepted PPT requests balance with all terminal categories after stop", failures);
			succeeded &= Check(saved->presentationLanePageFailures == 0,
				"no failed pages within PPT lane loads", failures);
			return succeeded;
		}

		bool CheckPresentationPersistence(Inkeys::Window::Service& service,
			HWND drawpad, HWND presentation,
			const HostStyleCallbacks& callbacks, HostStartOptions options,
			HiddenPersistenceRoot& persistenceRoot, int& failures)
		{
			// 独立真实 Host 与 worker，持有测试根直到 RunMode 停止 Host。
			StopProduct();
			// 必须在下一次 Start 清空计数前核对上一轮退出保存。
			bool succeeded = CheckPresentationRequestBalance(failures);
			if (!Check(persistenceRoot.Create(L"Draw3HiddenPptPersistence-"),
				"create isolated presentation persistence root", failures)) return false;
			options.autoSaveRoot = persistenceRoot.path;
			if (!Check(StartProduct(drawpad, presentation, callbacks, options),
				"start hidden Host with real persistence worker", failures)) return false;

			PresentationDescriptor descriptor;
			descriptor.status = PresentationDescriptorStatus::StableSlideIds;
			descriptor.provider = "PowerPoint";
			descriptor.fullName = "C:\\hidden\\persistence-a.pptx";
			descriptor.presentationName = "persistence-a.pptx";
			descriptor.applicationProcessId = static_cast<std::int32_t>(GetCurrentProcessId());
			descriptor.slideShowHwnd = reinterpret_cast<std::intptr_t>(drawpad);
			descriptor.currentPage = 1;
			descriptor.totalPage = 3;
			descriptor.currentSlideId = 601;
			descriptor.slideIds = { 601, 602, 603 };
			descriptor.bindingRevision = 1;
			auto resolvedA = ResolvePresentationTarget(descriptor);
			descriptor.fullName = "C:\\hidden\\persistence-b.pptx";
			descriptor.presentationName = "persistence-b.pptx";
			descriptor.currentSlideId = 701;
			descriptor.slideIds = { 701, 702, 703 };
			auto resolvedB = ResolvePresentationTarget(descriptor);
			if (!Check(resolvedA && resolvedB,
				"derive persisted identities using production descriptor resolver", failures)) return false;
			auto targetA = *resolvedA;
			auto targetB = *resolvedB;
			targetA.sessionRevision = 31;
			targetB.sessionRevision = 32;
			const auto select = [&](Bridge::PresentationTarget& target, bool hasContent, const char* name)
			{
				const auto accepted = PublishProductPresentationTarget(target);
				if (!Check(accepted.has_value(), "persisted target accepted", failures)) return false;
				target.targetRevision = *accepted;
				const auto identity = Bridge::ReadyIdentityFor(target);
				const bool ready = Check(WaitUntil([identity, hasContent]
				{
					const auto state = ProductHost().RuntimeSnapshot();
					return state.workspace == Bridge::Workspace::Presentation &&
						state.presentationReady == identity && state.currentPageHasContent == hasContent;
				}), name, failures);
				return ready && Check(PublishProductPresentationUiReady(identity),
					"persisted target receives matching page UI commit", failures);
			};
			Bridge::ProductState pen;
			pen.tool = Bridge::Tool::Pen;
			pen.selectionMode = false;
			PublishProductState(pen);
			succeeded &= select(targetA, false, "persistent A starts with an empty first page");
			const auto firstIdentity = Bridge::ReadyIdentityFor(targetA);
			const auto beforeHeld = ProductHost().RuntimeSnapshot();
			const auto post = [&](HiddenTestContactPhase phase, int x, int y)
			{
				return PostMessageW(drawpad, kDraw3HiddenTestContactMessage,
					static_cast<WPARAM>(phase), MAKELPARAM(x, y)) != FALSE;
			};
			const auto writePage = [&](int x, int y, const char* name)
			{
				const bool posted = post(HiddenTestContactPhase::Down, x, y) &&
					post(HiddenTestContactPhase::Move, x + 45, y + 20) &&
					post(HiddenTestContactPhase::Up, x + 60, y + 25);
				return Check(posted && WaitUntil([]
				{
					const auto state = ProductHost().RuntimeSnapshot();
					return state.currentPageHasContent && !state.pen.active;
				}, 3s), name, failures);
			};
			succeeded &= Check(post(HiddenTestContactPhase::Down, 42, 50) &&
				post(HiddenTestContactPhase::Move, 110, 72), "post persistent held stroke", failures);
			succeeded &= Check(WaitUntil([beforeHeld]
			{
				const auto state = ProductHost().RuntimeSnapshot();
				return state.pen.active && state.pen.strokeId > beforeHeld.pen.strokeId && state.pen.inputSequence > 2;
			}), "persistent old page accepted still-down ink", failures);
			targetA.pageIndex = 1;
			targetA.slideId = 602;
			succeeded &= select(targetA, false, "held ink seals and saves before second page becomes ready");
			succeeded &= Check(!PublishProductPresentationUiReady(firstIdentity),
				"late first-page UI commit stays rejected with persistence enabled", failures);
			succeeded &= Check(post(HiddenTestContactPhase::Move, 210, 150) &&
				post(HiddenTestContactPhase::Up, 240, 180), "retire old physical contact after persistent switch", failures);
			succeeded &= Check(WaitUntil([beforeHeld]
			{
				const auto state = ProductHost().RuntimeSnapshot();
				return state.inputRecycled > beforeHeld.inputRecycled && !state.currentPageHasContent;
			}), "late physical terminal cannot contaminate persisted second page", failures);
			// 末张真实幻灯片与结束页写不同笔迹，跨页和冷读均不能把它们合并。
			targetA.pageIndex = 2;
			targetA.slideId = 603;
			succeeded &= select(targetA, false, "last real slide starts empty");
			succeeded &= writePage(55, 60, "last real slide accepts ink A");
			targetA.pageKind = Bridge::PresentationPageKind::EndScreen;
			targetA.pageIndex = targetA.totalPages;
			targetA.slideId.reset();
			succeeded &= select(targetA, false, "first end screen has an independent empty canvas");
			succeeded &= writePage(150, 80, "end screen accepts ink B");
			succeeded &= Check(PublishProductCommand(Bridge::CommandType::Undo) ==
			Bridge::CommandResult::Accepted && WaitUntil([]
			{
				return !ProductHost().RuntimeSnapshot().currentPageHasContent;
			}, 3s), "end screen Undo affects only its own ink", failures);
			succeeded &= Check(PublishProductCommand(Bridge::CommandType::Redo) ==
			Bridge::CommandResult::Accepted && WaitUntil([]
			{
				return ProductHost().RuntimeSnapshot().currentPageHasContent;
			}, 3s), "end screen Redo restores only its own ink", failures);
			const auto beforeEndClear = ProductHost().RuntimeSnapshot();
			succeeded &= Check(PublishProductCommand(Bridge::CommandType::Clear) ==
				Bridge::CommandResult::Accepted && WaitUntil([beforeEndClear]
			{
				const auto state = ProductHost().RuntimeSnapshot();
				return state.clearCommandCount > beforeEndClear.clearCommandCount &&
					!state.currentPageHasContent;
			}, 3s), "end screen Clear changes only its own canvas", failures);
			succeeded &= Check(PublishProductCommand(Bridge::CommandType::Undo) ==
				Bridge::CommandResult::Accepted && WaitUntil([]
			{
				return ProductHost().RuntimeSnapshot().currentPageHasContent;
			}, 5s), "end screen Undo restores its Clear boundary", failures);
			succeeded &= Check(PublishProductCommand(Bridge::CommandType::Redo) ==
				Bridge::CommandResult::Accepted && WaitUntil([]
			{
				return !ProductHost().RuntimeSnapshot().currentPageHasContent;
			}, 5s), "end screen Redo clears only its own canvas", failures);
			succeeded &= Check(PublishProductCommand(Bridge::CommandType::Undo) ==
				Bridge::CommandResult::Accepted && WaitUntil([]
			{
				return ProductHost().RuntimeSnapshot().currentPageHasContent;
			}, 5s), "end screen remains writable after Clear history", failures);
			targetA.pageKind = Bridge::PresentationPageKind::Slide;
			targetA.pageIndex = 2;
			targetA.slideId = 603;
			succeeded &= select(targetA, true, "return from end screen restores last real slide ink A");
			targetA.pageKind = Bridge::PresentationPageKind::EndScreen;
			targetA.pageIndex = targetA.totalPages;
			targetA.slideId.reset();
			succeeded &= select(targetA, true, "return to end screen restores its own ink B");
			// 新笔取消 Clear 重做分支，停放后该页才可按正常资格驱逐。
			const auto beforeEndBranch = ProductHost().RuntimeSnapshot();
			const auto beforeParkWrites = ProductHost().HiddenPersistenceSnapshot();
			succeeded &= writePage(175, 125, "new end-page stroke retires the Clear redo branch");
			succeeded &= Check(WaitUntil([beforeEndBranch]
			{
				const auto state = ProductHost().RuntimeSnapshot();
				return state.inputRecycled > beforeEndBranch.inputRecycled && !state.canRedo;
			}), "end page becomes eligible for cold re-entry after its write", failures);
			succeeded &= select(targetB, false, "dirty A parks at independent persistent B");
			const auto parkedIdentity = Bridge::ReadyIdentityFor(targetB);
			std::optional<HiddenPresentationFile> originalFile;
			succeeded &= Check(WaitUntil([&]
			{
				const auto persisted = ProductHost().HiddenPersistenceSnapshot();
				if (!beforeParkWrites || !persisted ||
					persisted->presentationCommitted <= beforeParkWrites->presentationCommitted) return false;
				auto file = ReadHiddenPresentationFile(options.autoSaveRoot, targetA);
				if (!file || file->read.document->canvases.size() != 3) return false;
				const auto& pages = file->read.document->canvases;
				const auto end = std::find_if(pages.begin(), pages.end(), [](const auto& canvas)
				{
					return draw3::uink::EffectiveUInkPageKind(canvas) == 1;
				});
				if (end == pages.end() || end->content.size() != 2 ||
					!std::holds_alternative<draw3::uink::UInkInk>(end->content.front()) ||
					!std::holds_alternative<draw3::uink::UInkInk>(end->content.back())) return false;
				originalFile = std::move(file);
				return true;
			}), "parked write publishes a single complete UInk 1.1 file", failures);
			if (!originalFile) return false;
			const auto beforeCold = ProductHost().HiddenPersistenceSnapshot();
			const auto inkFingerprint = [](const draw3::uink::UInkCanvas& canvas)
			{
				std::uint64_t hash = 1469598103934665603ull;
				for (const auto& item : canvas.content)
					if (const auto* ink = std::get_if<draw3::uink::UInkInk>(&item))
					{
						hash = (hash ^ ink->points.size()) * 1099511628211ull;
						for (const auto& point : ink->points)
						{
							hash = (hash ^ std::bit_cast<std::uint32_t>(point.x)) *
								1099511628211ull;
							hash = (hash ^ std::bit_cast<std::uint32_t>(point.y)) *
								1099511628211ull;
						}
					}
				return hash;
			};
			const auto& originalPages = originalFile->read.document->canvases;
			const draw3::uink::UInkCanvas* firstSlide = nullptr;
			const draw3::uink::UInkCanvas* lastSlide = nullptr;
			const draw3::uink::UInkCanvas* endScreen = nullptr;
			for (const auto& canvas : originalPages)
			{
				succeeded &= Check(draw3::uink::EffectiveUInkBinding(canvas) == 0,
					"durable stable pages use the effective SlideID binding", failures);
				if (canvas.slideId == 601) firstSlide = &canvas;
				if (canvas.slideId == 603) lastSlide = &canvas;
				if (draw3::uink::EffectiveUInkPageKind(canvas) == 1) endScreen = &canvas;
			}
			const bool separateEndContents = firstSlide && lastSlide && endScreen &&
				!firstSlide->content.empty() && !lastSlide->content.empty() && !endScreen->content.empty() &&
				lastSlide->pageGuid != endScreen->pageGuid && firstSlide->pageGuid != endScreen->pageGuid &&
				endScreen->pageIndex == 3 && endScreen->pageNumber == 4 && !endScreen->slideId;
			succeeded &= Check(separateEndContents,
				"one UInk file contains distinct first, last and official end-page content", failures);
			if (!separateEndContents) return false;
			const auto a = inkFingerprint(*lastSlide);
			const auto b = inkFingerprint(*firstSlide);
			const auto z = inkFingerprint(*endScreen);
			succeeded &= Check(a != b && a != z && b != z,
				"real UInk coordinates distinguish Selection A/B/Z content", failures);
			// 同一次 Host 运行内，从已驱逐的 lane 恢复；直接选结束页并按新拓扑投影。
			++targetA.sessionRevision;
			targetA.slideIds = { 603, 601, 602 };
			targetA.pageKind = Bridge::PresentationPageKind::EndScreen;
			targetA.pageIndex = targetA.totalPages;
			targetA.slideId.reset();
			succeeded &= select(targetA, true,
				"cold lane enters end screen before any normal slide and restores ink B");
			const auto afterCold = ProductHost().HiddenPersistenceSnapshot();
			succeeded &= Check(beforeCold && afterCold &&
				afterCold->presentationLoaded > beforeCold->presentationLoaded,
				"same-run re-entry loaded A from the real paged worker", failures);
			targetA.pageKind = Bridge::PresentationPageKind::Slide;
			targetA.pageIndex = 1;
			targetA.slideId = 601;
			succeeded &= select(targetA, true, "cold reload restores sealed old-page ink at reordered SlideID");
			succeeded &= Check(!PublishProductPresentationUiReady(parkedIdentity),
				"parked document UI commit cannot open the cold lane", failures);
			targetA.pageIndex = 0;
			targetA.slideId = 603;
			succeeded &= select(targetA, true, "cold reorder preserves last-slide ink A");
			targetA.pageIndex = 2;
			targetA.slideId = 602;
			succeeded &= select(targetA, false, "cold reload proves late old-contact packets never saved onto the second SlideID");
			targetA.pageKind = Bridge::PresentationPageKind::EndScreen;
			targetA.pageIndex = targetA.totalPages;
			targetA.slideId.reset();
			succeeded &= select(targetA, true, "cold reload restores end-page ink B after normal SlideID reorder");
			// 选择态连续切换有内容页时，布尔值相同仍需等待新内容版本与 ULW 呈现收敛。
			Bridge::ProductState selectionView = pen;
			selectionView.selectionMode = true;
			PublishProductState(selectionView);
			const auto selectInSelection = [&](Bridge::PresentationTarget& target,
				bool hasContent, const char* name)
			{
				const auto before = ProductHost().RuntimeSnapshot();
				if (!select(target, hasContent, name)) return false;
				const auto identity = Bridge::ReadyIdentityFor(target);
				const bool contentWake = ProductHost().WaitForContentRevision(
					before.contentRevision, 2000);
				const bool settled = WaitUntil([identity, before, hasContent]
				{
					const auto state = ProductHost().RuntimeSnapshot();
					return state.running && state.selectionMode &&
						state.workspace == Bridge::Workspace::Presentation &&
						state.presentationReady == identity &&
						state.currentPageHasContent == hasContent &&
						state.contentRevision > before.contentRevision &&
						state.presentedContentRevision == state.contentRevision &&
						state.requestedOutputTarget == (HostModeUsesAuxiliarySelection(state.presentationMode)
							? HostOutputTarget::SelectionUlw : HostOutputTarget::PrimaryDrawpad) &&
						state.readyOutputTarget == state.requestedOutputTarget &&
						state.readyOutputRevision == state.requestedOutputRevision &&
						(hasContent || !HostModeUsesAuxiliarySelection(state.presentationMode) ||
							state.auxiliaryFullFrameClean);
				}, 3s);
				if (!Check(contentWake && settled,
					"Selection page content revision reaches the presented ULW frame", failures))
				{
					const auto state = ProductHost().RuntimeSnapshot();
					std::fprintf(stderr,
						"[Draw3Hidden] Selection %s page=%zu has=%d content=%llu presented=%llu output=%u/%u revision=%llu/%llu\n",
						name, state.currentPageIndex, state.currentPageHasContent,
						static_cast<unsigned long long>(state.contentRevision),
						static_cast<unsigned long long>(state.presentedContentRevision),
						static_cast<unsigned>(state.requestedOutputTarget),
						static_cast<unsigned>(state.readyOutputTarget),
						static_cast<unsigned long long>(state.requestedOutputRevision),
						static_cast<unsigned long long>(state.readyOutputRevision));
					return false;
				}
				const auto state = ProductHost().RuntimeSnapshot();
				const bool auxiliary = HostModeUsesAuxiliarySelection(state.presentationMode);
				const auto surface = ResolveDrawpadPresentationSurface(
					state.selectionMode, state.currentPageHasContent, state.laserVisible,
					state.auxiliaryFullFrameClean, auxiliary);
				if (!auxiliary)
				{
					// ULW 单窗口：选择态由穿透的主 Drawpad 承担，空页也保持主窗可见、辅助窗隐藏。
					const bool shown = surface == DrawpadPresentationSurface::Primary &&
						service.SetClickThrough(Inkeys::Window::WindowRole::Drawpad, true) &&
						service.SetDrawpadSurfaceVisibility(Inkeys::Window::DrawpadSurfaceVisibility::Primary) &&
						IsWindowVisible(drawpad) && !IsWindowVisible(presentation);
					const bool hidden = service.SetDrawpadSurfaceVisibility(
						Inkeys::Window::DrawpadSurfaceVisibility::Hidden);
					return Check(shown && hidden, name, failures);
				}
				const auto expected = hasContent
					? Inkeys::Window::DrawpadSurfaceVisibility::Presentation
					: Inkeys::Window::DrawpadSurfaceVisibility::Hidden;
				return Check(surface == (hasContent
					? DrawpadPresentationSurface::Presentation
					: DrawpadPresentationSurface::Hidden) &&
					service.SetDrawpadSurfaceVisibility(expected) &&
					!IsWindowVisible(drawpad) &&
					((IsWindowVisible(presentation) != FALSE) == hasContent) &&
					(!hasContent || CheckPresentationWindowStyle(presentation, failures)),
					name, failures);
			};
			targetA.pageKind = Bridge::PresentationPageKind::Slide;
			targetA.pageIndex = 0;
			targetA.slideId = 603;
			succeeded &= selectInSelection(targetA, true, "Selection A shows the real slide ink");
			targetA.pageIndex = 1;
			targetA.slideId = 601;
			succeeded &= selectInSelection(targetA, true, "Selection B shows another inked slide");
			targetA.pageIndex = 0;
			targetA.slideId = 603;
			succeeded &= selectInSelection(targetA, true, "Selection returns to A without tool change");
			targetA.pageIndex = 2;
			targetA.slideId = 602;
			succeeded &= selectInSelection(targetA, false, "Selection E hides an empty slide");
			targetA.pageIndex = 1;
			targetA.slideId = 601;
			succeeded &= selectInSelection(targetA, true, "Selection returns to B");
			targetA.pageKind = Bridge::PresentationPageKind::EndScreen;
			targetA.pageIndex = targetA.totalPages;
			targetA.slideId.reset();
			succeeded &= selectInSelection(targetA, true, "Selection Z shows independent end ink");
			targetA.pageKind = Bridge::PresentationPageKind::Slide;
			targetA.pageIndex = 0;
			targetA.slideId = 603;
			succeeded &= selectInSelection(targetA, true, "Selection returns from Z to A");
			targetA.pageIndex = 2;
			targetA.slideId = 602;
			succeeded &= selectInSelection(targetA, false, "Selection returns to empty E");
			succeeded &= selectInSelection(targetB, false, "Selection changes between two empty documents");
			succeeded &= selectInSelection(targetA, false, "Selection restores empty E after document switch");
			targetA.pageKind = Bridge::PresentationPageKind::EndScreen;
			targetA.pageIndex = targetA.totalPages;
			targetA.slideId.reset();
			succeeded &= selectInSelection(targetA, true, "Selection returns to Z before held-contact exit");
			const auto beforeDuplicate = ProductHost().RuntimeSnapshot();
			const auto duplicateRevision = PublishProductPresentationTarget(targetA);
			succeeded &= Check(duplicateRevision == targetA.targetRevision &&
				ProductHost().RuntimeSnapshot().contentRevision == beforeDuplicate.contentRevision,
				"identical accepted target does not republish content", failures);
			succeeded &= Check(service.SetDrawpadSurfaceVisibility(
				Inkeys::Window::DrawpadSurfaceVisibility::Hidden),
				"hide Selection ULW before returning to pen", failures);
			PublishProductState(pen);
			succeeded &= Check(WaitUntil([targetA]
			{
				const auto state = ProductHost().RuntimeSnapshot();
				return !state.selectionMode &&
					state.presentationReady == Bridge::ReadyIdentityFor(targetA) &&
					state.requestedOutputTarget == HostOutputTarget::PrimaryDrawpad &&
					state.readyOutputTarget == HostOutputTarget::PrimaryDrawpad &&
					state.readyOutputRevision == state.requestedOutputRevision &&
					state.presentedContentRevision == state.contentRevision;
			}, 3s), "pen mode remains usable after Selection paging", failures);
			// 真退出时仍按下的旧笔只在结束页收尾；它的后续 Move/Up 不得写到桌面。
			const auto beforeExit = ProductHost().RuntimeSnapshot();
			succeeded &= Check(post(HiddenTestContactPhase::Down, 70, 90) &&
				post(HiddenTestContactPhase::Move, 125, 115) && WaitUntil([]
				{
					return ProductHost().RuntimeSnapshot().pen.active;
				}, 2s), "end-page held contact accepted before real workspace exit", failures);
			PublishProductWorkspace(Bridge::Workspace::Desktop);
			Bridge::ProductState selection = pen;
			selection.selectionMode = true;
			PublishProductState(selection);
			succeeded &= Check(WaitUntil([]
			{
				const auto state = ProductHost().RuntimeSnapshot();
				return state.workspace == Bridge::Workspace::Desktop &&
					state.selectionMode && !state.currentPageHasContent && !state.pen.active;
			}, 3s), "held end stroke settles before empty desktop selection", failures);
			succeeded &= Check(post(HiddenTestContactPhase::Move, 180, 150) &&
				post(HiddenTestContactPhase::Up, 185, 155) && WaitUntil([beforeExit]
				{
					const auto state = ProductHost().RuntimeSnapshot();
					return state.inputRecycled > beforeExit.inputRecycled &&
						!state.currentPageHasContent;
				}, 3s), "late physical terminal cannot write the new desktop", failures);
			succeeded &= Check(service.SetDrawpadSurfaceVisibility(
				Inkeys::Window::DrawpadSurfaceVisibility::Hidden),
				"restore hidden integration windows after Selection paging", failures);
			StopProduct(); // 以真实退出屏障排空冷投影和末页笔迹的写入。
			succeeded &= CheckPresentationRequestBalance(failures);
			const auto continued = ReadHiddenPresentationFile(options.autoSaveRoot, targetA);
			succeeded &= Check(continued && continued->path == originalFile->path &&
				continued->read.document->header.guid == originalFile->read.document->header.guid &&
				continued->read.document->headerExtension->workspaces.front().guid ==
					originalFile->read.document->headerExtension->workspaces.front().guid &&
				continued->read.validPrefixLength > originalFile->read.validPrefixLength,
				"same-run re-entry appends to the same file and Workspace", failures);
			if (continued)
			{
				const auto& pages = continued->read.document->canvases;
				const auto matchesPage = [&](const auto& original, std::size_t index)
				{
					return std::count_if(pages.begin(), pages.end(), [&](const auto& page)
					{
						return page.pageGuid == original.pageGuid && page.slideId == original.slideId &&
							page.pageIndex == index && page.pageNumber == index + 1 &&
							draw3::uink::EffectiveUInkPageKind(page) ==
								draw3::uink::EffectiveUInkPageKind(original);
					}) == 1;
				};
				succeeded &= Check(pages.size() == 3 && matchesPage(*lastSlide, 0) &&
					matchesPage(*firstSlide, 1) && matchesPage(*endScreen, 3),
					"cold SlideID reorder persists new pageIndex and pageNumber with stable GUIDs", failures);
			}
			if (!Check(StartProduct(drawpad, presentation, callbacks, options),
				"restart hidden Host from the same isolated persistence root", failures)) return false;
			const auto restarted = ProductHost().RuntimeSnapshot();
			succeeded &= Check(restarted.running &&
				restarted.workspace == Bridge::Workspace::Desktop &&
				!restarted.presentationReady && !restarted.presentationUiReady &&
				!PublishProductPresentationUiReady(parkedIdentity),
				"Host restart clears old presentation and UI readiness", failures);
			if (succeeded) Report("PASS", "real Host held-contact save, drain, cold reload and SlideID reorder");
			return succeeded;
		}

		bool RunMode(Inkeys::Window::Service& service, StyleContext& styleContext,
			HWND magnifierHost, HWND freeze, HWND drawpad, HWND presentation,
			HostPresentationMode requiredMode,
			bool allowDirectComposition, bool exerciseCommands,
			bool exerciseUlwDirtyRect, int& failures, bool exerciseEraser = false)
		{
			const std::uint64_t styleCallsBefore =
				styleContext.callCount.load(std::memory_order_acquire);
			const HostStyleCallbacks callbacks{ &styleContext, &ApplyDrawpadStyle };
			HostStartOptions options{ requiredMode };
			options.enableHiddenTestContactInjection = exerciseCommands || exerciseEraser;
			options.allowDirectComposition = allowDirectComposition;
			options.requirePresentationUiReady = true;
			HiddenPersistenceRoot commandRoot, presentationRoot, eraserRoot;
			if (exerciseCommands)
			{
				// PPT 命令经过真实异步加载，所有产物保留到 Host 停止后再清理。
				if (!Check(commandRoot.Create(L"Draw3HiddenPptCommands-"),
					"create unique hidden command persistence root", failures)) return false;
				options.autoSaveRoot = commandRoot.path;
			}
			if(exerciseEraser)
			{
				if (!Check(eraserRoot.Create(L"Draw3HiddenEraser-"),
					"create isolated eraser round-trip root", failures)) return false;
				// 隐藏 HWND 位于屏幕外；注入明确的逻辑像素表面，不伪造 EDID 或实测物理尺寸。
				SpeedEraser::DisplayScale scale;scale.monitor=1;scale.generation=7;
				scale.pixelWidth=320;scale.pixelHeight=240;scale.logicalOutputKnown=true;
				options.hiddenTestDisplayScale=scale;
			}
			HiddenViewportObservation viewportObservation;
			HostRuntimeCallbacks runtimeCallbacks;
			runtimeCallbacks.context = &viewportObservation;
			runtimeCallbacks.whiteboardViewportChanged = &HiddenViewportObservation::Observe;
			// 回调借用本栈对象；异常/提前返回时也先 join Host，再销毁观测存储。
			struct StopObservedHost { ~StopObservedHost() { StopProduct(); } } stopObservedHost;
			if (!Check(StartProduct(drawpad, presentation, callbacks, options, runtimeCallbacks),
				"start real Draw3 host", failures))
				return false;

			if(exerciseEraser)
			{
				// 在 RTS context 已建立后才启用，验证缓存补打；真实 packet 仍需设备手工采集。
				auto diagnostics=ProductHost().EraserDevelopmentOptions();
				diagnostics.touchAreaTrace=true;
				ProductHost().SetEraserDevelopmentOptions(diagnostics);
			}
			bool modeSucceeded = true;
			auto snapshot = ProductHost().RuntimeSnapshot();
			// 每次启动都是空历史，不能继承上一个 Host 的可用性快照。
			modeSucceeded &= Check(!snapshot.canUndo && !snapshot.canRedo,
				"fresh host starts with Undo and Redo unavailable", failures);
			const auto modeDownBaseline=snapshot.inputDownPublished;
			const auto modeRecycledBaseline=snapshot.inputRecycled;
			modeSucceeded &= Check(snapshot.running && snapshot.firstFrameReady &&
				snapshot.lastPresentSucceeded && snapshot.successfulPresentCount >= 1,
				"first transparent frame", failures);
			if (requiredMode != HostPresentationMode::Automatic)
				modeSucceeded &= Check(snapshot.presentationMode == requiredMode,
					"forced presenter used the requested real backend", failures);
			else
				// 自动候选：DComp（允许时）/ Win7Dwm（仅 Win7 且环境可用）/ ULW。
				modeSucceeded &= Check(
					snapshot.presentationMode == HostPresentationMode::UlwDirtyRect ||
					(allowDirectComposition && snapshot.presentationMode ==
						HostPresentationMode::DirectCompositionVisualTree) ||
					(IsWin7DwmAvailable() && snapshot.presentationMode == HostPresentationMode::DwmBlurBehind),
					"automatic fallback selected only DComp, Win7Dwm or ULW", failures);
			modeSucceeded &= CheckPresentationStyle(drawpad, snapshot.presentationMode, failures);
			modeSucceeded &= CheckPresentationWindowStyle(presentation, failures);
			modeSucceeded &= Check(SendMessageW(drawpad, WM_MOUSEACTIVATE,
				reinterpret_cast<WPARAM>(drawpad),
				MAKELPARAM(HTCLIENT, WM_LBUTTONDOWN)) == MA_NOACTIVATE,
				"primary Drawpad mouse input never activates the overlay", failures);
			modeSucceeded &= Check(styleContext.callCount.load(std::memory_order_acquire) >
				styleCallsBefore, "presenter used Window Service style callback", failures);
			modeSucceeded &= Check(!IsWindowVisible(magnifierHost) && !IsWindowVisible(freeze) &&
				!IsWindowVisible(drawpad) && !IsWindowVisible(presentation),
				"all integration HWNDs remain invisible", failures);
			modeSucceeded &= Check(GetWindow(freeze, GW_OWNER) == magnifierHost &&
				GetWindow(drawpad, GW_OWNER) == presentation &&
				GetWindow(presentation, GW_OWNER) == freeze,
				"Drawpad remains owned by Presentation below Freeze", failures);
			// 产品 ULW 由穿透的主 Drawpad 承担桌面选择态：目标恒为主画布、选择态切换不推进 revision。
			(void)WaitUntil([] { return ProductHost().RuntimeSnapshot().firstFrameReady; });
			const bool ulwSingleWindow = ProductHost().RuntimeSnapshot().presentationMode == HostPresentationMode::UlwDirtyRect;
			const HostOutputTarget selectionTarget = ulwSingleWindow
				? HostOutputTarget::PrimaryDrawpad : HostOutputTarget::SelectionUlw;
			modeSucceeded &= Check(WaitUntil([selectionTarget, ulwSingleWindow]
			{
				const auto state = ProductHost().RuntimeSnapshot();
				return state.selectionMode &&
					state.requestedOutputTarget == selectionTarget &&
					state.readyOutputTarget == selectionTarget &&
					state.readyOutputRevision == state.requestedOutputRevision &&
					state.presentedContentRevision == state.contentRevision &&
					(ulwSingleWindow || state.auxiliaryFullFrameClean);
			}), "initial selection target completes a frame", failures);
			const auto initialSelection = ProductHost().RuntimeSnapshot();
			Bridge::ProductState drawingState{};
			drawingState.selectionMode = false;
			PublishProductState(drawingState);
			modeSucceeded &= Check(WaitUntil([initialSelection, ulwSingleWindow]
			{
				const auto state = ProductHost().RuntimeSnapshot();
				return !state.selectionMode &&
					state.requestedOutputTarget == HostOutputTarget::PrimaryDrawpad &&
					state.readyOutputTarget == HostOutputTarget::PrimaryDrawpad &&
					state.readyOutputRevision == state.requestedOutputRevision &&
					(ulwSingleWindow || state.requestedOutputRevision > initialSelection.requestedOutputRevision) &&
					state.presentedContentRevision == state.contentRevision;
			}), "drawing mode preheats the primary target before readiness", failures);
			const auto primaryReady = ProductHost().RuntimeSnapshot();
			modeSucceeded &= Check(service.SetDrawpadSurfaceVisibility(
				Inkeys::Window::DrawpadSurfaceVisibility::Primary) &&
				IsWindowVisible(drawpad) && !IsWindowVisible(presentation),
				"real Host primary output has a visible non-through Drawpad", failures);
			modeSucceeded &= Check(SendMessageW(drawpad, kHiddenCaptureProbeMessage, 1, 0) == 1,
				"owner thread captures only the primary Drawpad for exit probe", failures);
			Bridge::ProductState selectionState{};
			selectionState.selectionMode = true;
			PublishProductState(selectionState);
			// Selection 输出尚未就绪时保留旧表面，正常交接不制造双隐藏空档。
			modeSucceeded &= Check(IsWindowVisible(drawpad) && !IsWindowVisible(presentation),
				"pending Selection keeps the previous primary frame visible", failures);
			modeSucceeded &= Check(WaitUntil([primaryReady, selectionTarget, ulwSingleWindow]
			{
				const auto state = ProductHost().RuntimeSnapshot();
				return state.selectionMode &&
					state.requestedOutputTarget == selectionTarget &&
					state.readyOutputTarget == selectionTarget &&
					state.readyOutputRevision == state.requestedOutputRevision &&
					(ulwSingleWindow ? state.requestedOutputRevision == primaryReady.requestedOutputRevision
						: state.requestedOutputRevision > primaryReady.requestedOutputRevision) &&
					state.presentedContentRevision == state.contentRevision &&
					(ulwSingleWindow || state.auxiliaryFullFrameClean);
			}), ulwSingleWindow ? "ULW selection keeps the primary target without re-targeting"
				: "selection mode advances generation and restores clean ULW", failures);
			if (ulwSingleWindow)
			{
				// 与产品稳定态一致：先穿透再提交 Primary，可见的穿透主窗也必须释放既有捕获。
				modeSucceeded &= Check(service.SetClickThrough(Inkeys::Window::WindowRole::Drawpad, true) &&
					service.SetDrawpadSurfaceVisibility(Inkeys::Window::DrawpadSurfaceVisibility::Primary) &&
					IsWindowVisible(drawpad) && !IsWindowVisible(presentation) &&
					(static_cast<DWORD>(GetWindowLongPtrW(drawpad, GWL_EXSTYLE)) & WS_EX_TRANSPARENT) != 0,
					"ULW Selection keeps the click-through primary Drawpad visible", failures);
				modeSucceeded &= Check(SendMessageW(drawpad, kHiddenCaptureProbeMessage, 0, 0) == 0,
					"ULW Selection releases primary capture on its owner thread", failures);
			}
			else
			{
				modeSucceeded &= Check(service.SetDrawpadSurfaceVisibility(
					Inkeys::Window::DrawpadSurfaceVisibility::Presentation) &&
					!IsWindowVisible(drawpad) && IsWindowVisible(presentation) &&
					(static_cast<DWORD>(GetWindowLongPtrW(presentation, GWL_EXSTYLE)) &
						(WS_EX_LAYERED | WS_EX_TRANSPARENT)) ==
						(WS_EX_LAYERED | WS_EX_TRANSPARENT),
					"ready Selection restores only the layered through surface", failures);
				modeSucceeded &= Check(SendMessageW(drawpad, kHiddenCaptureProbeMessage, 0, 0) == 0,
					"ready Selection handoff releases primary capture on its owner thread", failures);
			}
			modeSucceeded &= Check(service.SetDrawpadSurfaceVisibility(
				Inkeys::Window::DrawpadSurfaceVisibility::Hidden) &&
				!IsWindowVisible(drawpad) && !IsWindowVisible(presentation),
				"Selection transition restores hidden offscreen windows", failures);
			if (ulwSingleWindow)
				modeSucceeded &= Check(service.SetClickThrough(Inkeys::Window::WindowRole::Drawpad, false),
					"ULW test restores primary Drawpad input before command exercises", failures);

			if (exerciseCommands)
			{
				// 上段仍处于电脑交互模式；先走正式 Bridge 切回绘图，不能在选择模式下注入并期待落笔。
				PublishProductState(drawingState);
				modeSucceeded &= Check(WaitUntil([]
				{
					const auto state = ProductHost().RuntimeSnapshot();
					return !state.selectionMode && state.lastPresentSucceeded &&
						state.requestedOutputTarget == HostOutputTarget::PrimaryDrawpad &&
						state.readyOutputTarget == HostOutputTarget::PrimaryDrawpad &&
						state.readyOutputRevision == state.requestedOutputRevision &&
						state.presentedContentRevision == state.contentRevision;
				}), "command fixture restores real drawing readiness before contact injection", failures);
				// 通过隐藏 Drawpad 的 WndProc mailbox 注入完整 Down/Move/Up，
				// 不调用 SendInput，也不绕过真实绘制线程直接访问 Renderer。
				// 仅比较当前命令场景内的准入与终态。
				const auto commandPersistenceBaseline = ProductHost().HiddenPersistenceSnapshot();
				const auto beforeContact = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(beforeContact.completedStrokeKind ==
					Bridge::CompletedStrokeKind::None,
					"fresh Host has no completed stroke kind", failures);
				const auto postContact = [&](HiddenTestContactPhase phase, int x, int y)
				{
					return PostMessageW(drawpad, kDraw3HiddenTestContactMessage,
						static_cast<WPARAM>(phase), MAKELPARAM(x, y)) != FALSE;
				};
				modeSucceeded &= Check(postContact(HiddenTestContactPhase::Down, 48, 64) &&
					postContact(HiddenTestContactPhase::Move, 96, 80) &&
					postContact(HiddenTestContactPhase::Move, 128, 112) &&
					postContact(HiddenTestContactPhase::Up, 160, 128),
					"post hidden contact sequence through Drawpad mailbox", failures);
				modeSucceeded &= Check(WaitUntil([beforeContact]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.inputDownPublished > beforeContact.inputDownPublished &&
							state.inputMovePublished >= beforeContact.inputMovePublished + 2 &&
							state.inputTerminalPublished > beforeContact.inputTerminalPublished &&
							state.inputRecycled > beforeContact.inputRecycled &&
							state.successfulPresentCount > beforeContact.successfulPresentCount &&
							state.currentPageHasContent &&
							state.completedStrokeKind == Bridge::CompletedStrokeKind::Drawing;
					}), "hidden contact reached Draw3 consumer and presented", failures);

				modeSucceeded &= Check(WaitUntil([]
					{
						return ProductHost().RuntimeSnapshot().pageCount >= 1;
					}), "document initialized on drawing thread", failures);
				auto pageZeroContent = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(pageZeroContent.currentPageHasContent &&
					pageZeroContent.contentRevision > beforeContact.contentRevision,
					"stored stroke publishes current page content", failures);

				const auto beforeNextPage = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(PublishProductCommand(Bridge::CommandType::NextPage) ==
					Bridge::CommandResult::Accepted, "next page command accepted", failures);
				modeSucceeded &= Check(WaitUntil([beforeNextPage]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.nextPageCommandCount > beforeNextPage.nextPageCommandCount &&
							state.pageCount >= 2 && state.currentPageIndex == 1 &&
							!state.currentPageHasContent &&
							state.completedStrokeKind == Bridge::CompletedStrokeKind::Drawing;
					}), "switching to a blank page publishes no content", failures);
				const auto pageOneEmpty = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(pageOneEmpty.contentRevision >
					pageZeroContent.contentRevision,
					"content revision advances on a boolean state change", failures);

				// 空页上的橡皮虽然视觉仍为空，也必须作为历史内容保留。
				Bridge::ProductState eraserState{};
				eraserState.tool = Bridge::Tool::FixedEraser;
				eraserState.selectionMode = false;
				PublishProductState(eraserState);
				std::this_thread::sleep_for(40ms); // 先让异步工具状态到达绘制线程，再注入实际笔划。
				const auto beforeEraser = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(postContact(HiddenTestContactPhase::Down, 72, 88) &&
					postContact(HiddenTestContactPhase::Move, 112, 104) &&
					postContact(HiddenTestContactPhase::Up, 144, 120),
					"post eraser history sequence on blank page", failures);
				modeSucceeded &= Check(WaitUntil([beforeEraser, pageOneEmpty]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.inputDownPublished > beforeEraser.inputDownPublished &&
							state.inputTerminalPublished > beforeEraser.inputTerminalPublished &&
							state.inputRecycled > beforeEraser.inputRecycled &&
							state.currentPageHasContent &&
							state.contentRevision > pageOneEmpty.contentRevision &&
							state.completedStrokeKind == Bridge::CompletedStrokeKind::Eraser;
					}), "eraser history counts as content on a visually blank page", failures);

				const auto beforePreviousPage = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(PublishProductCommand(Bridge::CommandType::PreviousPage) ==
					Bridge::CommandResult::Accepted, "previous page command accepted", failures);
				modeSucceeded &= Check(WaitUntil([beforePreviousPage]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.previousPageCommandCount >
							beforePreviousPage.previousPageCommandCount &&
							state.currentPageIndex == 0 && state.currentPageHasContent &&
							state.completedStrokeKind == Bridge::CompletedStrokeKind::Eraser;
					}), "returning to the first page restores its content state", failures);

				const auto beforeClear = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(PublishProductCommand(Bridge::CommandType::Clear) ==
					Bridge::CommandResult::Accepted, "clear command accepted", failures);
				modeSucceeded &= Check(WaitUntil([beforeClear]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.clearCommandCount > beforeClear.clearCommandCount &&
							!state.currentPageHasContent &&
							state.contentRevision > beforeClear.contentRevision &&
							state.completedStrokeKind == Bridge::CompletedStrokeKind::Eraser;
					}), "clear publishes an empty current page", failures);
				const auto afterClear = ProductHost().RuntimeSnapshot();

				modeSucceeded &= Check(PublishProductCommand(Bridge::CommandType::Undo) ==
					Bridge::CommandResult::Accepted, "undo after clear accepted", failures);
				modeSucceeded &= Check(WaitUntil([afterClear]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.undoCommandCount > afterClear.undoCommandCount &&
							state.currentPageHasContent &&
							state.contentRevision > afterClear.contentRevision &&
							state.completedStrokeKind == Bridge::CompletedStrokeKind::Eraser;
					}), "undo restores content removed by clear", failures);
				const auto afterUndo = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(afterUndo.currentPageHasContent,
					"undo clear republishes current page content", failures);

				modeSucceeded &= Check(PublishProductCommand(Bridge::CommandType::NextPage) ==
					Bridge::CommandResult::Accepted, "next page after clear accepted", failures);
				modeSucceeded &= Check(WaitUntil([afterUndo]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.nextPageCommandCount > afterUndo.nextPageCommandCount &&
							state.currentPageIndex == 1 && state.currentPageHasContent &&
							state.successfulPresentCount > afterUndo.successfulPresentCount;
					}), "clear preserves content on other pages", failures);
				const auto restoredOtherPage = ProductHost().RuntimeSnapshot();
				// Host内容通知只在空/非空变化时发布；同为非空的翻页用页号、命令和呈现验证。
				std::fprintf(stderr,"[ClearRoundtrip] page=%zu content=%d revision=%llu previous=%llu presents=%llu previousPresents=%llu\n",
					restoredOtherPage.currentPageIndex,restoredOtherPage.currentPageHasContent,
					static_cast<unsigned long long>(restoredOtherPage.contentRevision),static_cast<unsigned long long>(afterUndo.contentRevision),
					static_cast<unsigned long long>(restoredOtherPage.successfulPresentCount),static_cast<unsigned long long>(afterUndo.successfulPresentCount));
				modeSucceeded &= Check(PublishProductCommand(Bridge::CommandType::PreviousPage) ==
					Bridge::CommandResult::Accepted, "return to cleared page accepted", failures);
				modeSucceeded &= Check(WaitUntil([restoredOtherPage]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.previousPageCommandCount >
							 restoredOtherPage.previousPageCommandCount &&
							state.currentPageIndex == 0 && state.currentPageHasContent &&
							state.successfulPresentCount > restoredOtherPage.successfulPresentCount;
					}), "undo-restored page keeps its content after page round-trip", failures);

				// 真实 Controller 三态回归：命令必须作用于发布时的 PPT，而不是随后的 latest scene。
				Bridge::ProductState penState{};
				penState.tool = Bridge::Tool::Pen;
				penState.selectionMode = false;
				PublishProductState(penState);
				// Clear沿用active.empty的提交边界；队列接受后等待Up，事务完成后旧事件不能复活内容。
				const auto beforeActiveClear=ProductHost().RuntimeSnapshot();
				postContact(HiddenTestContactPhase::Down,70,80);
				postContact(HiddenTestContactPhase::Move,100,90);
				modeSucceeded &= Check(WaitUntil([beforeActiveClear]{return ProductHost().RuntimeSnapshot().inputDownPublished>beforeActiveClear.inputDownPublished;}),"active contact starts before Clear",failures);
				modeSucceeded &= Check(PublishProductCommand(Bridge::CommandType::Clear)==Bridge::CommandResult::Accepted,"active Clear accepted",failures);
				std::this_thread::sleep_for(50ms);
				modeSucceeded &= Check(ProductHost().RuntimeSnapshot().clearCommandCount==beforeActiveClear.clearCommandCount,"Clear respects active contact boundary",failures);
				const auto afterActiveClear=ProductHost().RuntimeSnapshot();
				postContact(HiddenTestContactPhase::Up,130,100);
				modeSucceeded &= Check(WaitUntil([afterActiveClear]{const auto s=ProductHost().RuntimeSnapshot();return s.inputTerminalPublished>afterActiveClear.inputTerminalPublished && s.clearCommandCount==afterActiveClear.clearCommandCount+1 && !s.currentPageHasContent;}),"late Up after Clear cannot resurrect content",failures);
				postContact(HiddenTestContactPhase::Up,130,100);std::this_thread::sleep_for(50ms);
				modeSucceeded &= Check(!ProductHost().RuntimeSnapshot().currentPageHasContent,"duplicate late Up leaves Clear result intact",failures);
				PublishProductCommand(Bridge::CommandType::Undo);
				modeSucceeded &= Check(WaitUntil([afterActiveClear]{const auto s=ProductHost().RuntimeSnapshot();return s.undoCommandCount>afterActiveClear.undoCommandCount && s.currentPageHasContent;}),"one Undo restores active Clear",failures);
				PublishProductCommand(Bridge::CommandType::Redo);
				modeSucceeded &= Check(WaitUntil([afterActiveClear]{const auto s=ProductHost().RuntimeSnapshot();return s.redoCommandCount>afterActiveClear.redoCommandCount && !s.currentPageHasContent;}),"one Redo reapplies active Clear",failures);
				PublishProductCommand(Bridge::CommandType::Undo);
				modeSucceeded &= Check(WaitUntil([]{return ProductHost().RuntimeSnapshot().currentPageHasContent;}),"restore Clear before scene tests",failures);
				const auto beforeFirstRecoveredStrokeUndo=ProductHost().RuntimeSnapshot();
				PublishProductCommand(Bridge::CommandType::Undo);
				modeSucceeded &= Check(WaitUntil([beforeFirstRecoveredStrokeUndo]{const auto s=ProductHost().RuntimeSnapshot();return s.undoCommandCount>beforeFirstRecoveredStrokeUndo.undoCommandCount && s.currentPageHasContent && s.successfulPresentCount>beforeFirstRecoveredStrokeUndo.successfulPresentCount;}),"Clear-restored canvas keeps older strokes undoable",failures);
				const auto beforeSecondRecoveredStrokeUndo=ProductHost().RuntimeSnapshot();
				PublishProductCommand(Bridge::CommandType::Undo);
				modeSucceeded &= Check(WaitUntil([beforeSecondRecoveredStrokeUndo]{const auto s=ProductHost().RuntimeSnapshot();return s.undoCommandCount>beforeSecondRecoveredStrokeUndo.undoCommandCount && !s.currentPageHasContent;}),"Clear-restored canvas can undo to empty",failures);
				const auto recoveredCanvasEmpty=ProductHost().RuntimeSnapshot();
				PublishProductCommand(Bridge::CommandType::Undo);
				modeSucceeded &= Check(WaitUntil([recoveredCanvasEmpty]{return ProductHost().RuntimeSnapshot().undoCommandCount>recoveredCanvasEmpty.undoCommandCount;}),"Undo at recovered canvas root is consumed",failures);
				const auto afterBlockedOlderCanvasUndo=ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(!afterBlockedOlderCanvasUndo.currentPageHasContent && afterBlockedOlderCanvasUndo.contentRevision==recoveredCanvasEmpty.contentRevision,"recovered canvas root cannot cross an older Clear",failures);
				PublishProductCommand(Bridge::CommandType::Redo);
				modeSucceeded &= Check(WaitUntil([afterBlockedOlderCanvasUndo]{const auto s=ProductHost().RuntimeSnapshot();return s.redoCommandCount>afterBlockedOlderCanvasUndo.redoCommandCount && s.currentPageHasContent;}),"Redo after recovered canvas Undo restores a stroke",failures);
				// 真实 Host/绘制线程回归：最近 Clear 的旧区间可撤空，前向重做仍保留后续两笔。
				const auto exerciseClearContinuation = [&](const char* scope, auto&& pageIsolation)
				{
					std::fprintf(stderr, "[ClearRedoContinuation] workspace=%s begin\n", scope);
					bool succeeded = true;
					const auto stroke = [&](int y)
					{
						const auto before = ProductHost().RuntimeSnapshot();
						return postContact(HiddenTestContactPhase::Down, 44, y)
							&& postContact(HiddenTestContactPhase::Move, 96, y + 8)
							&& postContact(HiddenTestContactPhase::Up, 148, y + 16)
							&& WaitUntil([before]
							{
								const auto state = ProductHost().RuntimeSnapshot();
								return state.inputRecycled > before.inputRecycled && state.currentPageHasContent;
							});
					};
					const auto command = [&](Bridge::CommandType type, bool content, const char* name)
					{
						const auto before = ProductHost().RuntimeSnapshot();
						const bool accepted = PublishProductCommand(type) == Bridge::CommandResult::Accepted;
						return Check(accepted && WaitUntil([before, type, content]
						{
							const auto state = ProductHost().RuntimeSnapshot();
							const bool processed = type == Bridge::CommandType::Clear
								? state.clearCommandCount > before.clearCommandCount
								: type == Bridge::CommandType::Undo
									? state.undoCommandCount > before.undoCommandCount
									: state.redoCommandCount > before.redoCommandCount;
							return processed && state.currentPageHasContent == content;
						}), name, failures);
					};
					succeeded &= command(Bridge::CommandType::Clear, false, "continuation setup seals the older interval");
					succeeded &= Check(stroke(40) && stroke(72), "continuation A has two committed strokes", failures);
					succeeded &= command(Bridge::CommandType::Clear, false, "continuation seals A behind the latest Clear");
					succeeded &= Check(stroke(112) && stroke(152), "continuation B has two committed strokes", failures);
					succeeded &= command(Bridge::CommandType::Undo, true, "continuation Undo B2 preserves B1");
					succeeded &= command(Bridge::CommandType::Undo, false, "continuation Undo B1 reaches the latest Clear");
					succeeded &= command(Bridge::CommandType::Undo, true, "continuation Undo Clear restores A");
					succeeded &= pageIsolation(true);
					succeeded &= command(Bridge::CommandType::Undo, true, "continuation Undo A2 preserves A1");
					succeeded &= command(Bridge::CommandType::Undo, false, "continuation Undo A1 reaches its sealed root");
					const auto empty = ProductHost().RuntimeSnapshot();
					succeeded &= command(Bridge::CommandType::Undo, false, "continuation older Clear Undo is consumed as noop");
					succeeded &= Check(ProductHost().RuntimeSnapshot().contentRevision == empty.contentRevision
						&& !ProductHost().RuntimeSnapshot().canUndo,
						"continuation never enters the interval before A", failures);
					succeeded &= command(Bridge::CommandType::Redo, true, "continuation Redo A1 precedes Clear");
					succeeded &= pageIsolation(false);
					succeeded &= command(Bridge::CommandType::Redo, true, "continuation Redo A2 precedes Clear");
					succeeded &= command(Bridge::CommandType::Redo, false, "continuation Redo Clear presents its empty boundary");
					succeeded &= Check(ProductHost().RuntimeSnapshot().canRedo,
						"continuation Clear keeps B redo available", failures);
					succeeded &= command(Bridge::CommandType::Redo, true, "continuation Redo B1 continues after Clear");
					succeeded &= Check(ProductHost().RuntimeSnapshot().canRedo,
						"continuation B2 remains after B1", failures);
					succeeded &= command(Bridge::CommandType::Redo, true, "continuation Redo B2 reaches the original latest state");
					succeeded &= Check(!ProductHost().RuntimeSnapshot().canRedo,
						"continuation is exhausted only after the original latest stroke", failures);
					succeeded &= command(Bridge::CommandType::Undo, true, "branch test Undo B2");
					succeeded &= command(Bridge::CommandType::Undo, false, "branch test Undo B1");
					succeeded &= command(Bridge::CommandType::Undo, true, "branch test restore A before new ink");
					succeeded &= Check(stroke(192) && !ProductHost().RuntimeSnapshot().canRedo,
						"new committed ink cancels the old Clear and forward B branch", failures);
					const auto branched = ProductHost().RuntimeSnapshot();
					succeeded &= command(Bridge::CommandType::Redo, true, "cancelled continuation Redo is consumed without clearing new ink");
					succeeded &= Check(ProductHost().RuntimeSnapshot().contentRevision == branched.contentRevision,
						"cancelled continuation does not mutate the new branch", failures);
					std::fprintf(stderr, "[ClearRedoContinuation] workspace=%s result=%s\n", scope, succeeded ? "PASS" : "FAIL");
					return succeeded;
				};
				modeSucceeded &= exerciseClearContinuation("Desktop", [&](bool)
				{
					const auto original = ProductHost().RuntimeSnapshot();
					if (!Check(PublishProductCommand(Bridge::CommandType::NextPage) == Bridge::CommandResult::Accepted,
						"continuation Desktop NextPage accepted", failures)) return false;
					if (!Check(WaitUntil([original]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.nextPageCommandCount > original.nextPageCommandCount && state.currentPageIndex == original.currentPageIndex + 1;
					}), "continuation moves to another Desktop page", failures)) return false;
					const auto other = ProductHost().RuntimeSnapshot();
					if (!Check(other.currentPageHasContent || !other.canUndo,
						"empty Desktop page does not borrow another page Clear undo", failures)) return false;
					if (!Check(PublishProductCommand(Bridge::CommandType::PreviousPage) == Bridge::CommandResult::Accepted,
						"continuation Desktop PreviousPage accepted", failures)) return false;
					return Check(WaitUntil([original, other]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.previousPageCommandCount > other.previousPageCommandCount
							&& state.currentPageIndex == original.currentPageIndex && state.currentPageHasContent && state.canRedo;
					}), "continuation returns to its own Desktop page with A and forward redo intact", failures);
				});
				const auto desktopBeforeInk = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(postContact(HiddenTestContactPhase::Down, 56, 72) &&
					postContact(HiddenTestContactPhase::Move, 104, 96) &&
					postContact(HiddenTestContactPhase::Up, 152, 120),
					"draw persistent Desktop ink before Presentation switching", failures);
				modeSucceeded &= Check(WaitUntil([desktopBeforeInk]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.workspace == Bridge::Workspace::Desktop &&
							state.currentPageHasContent &&
							state.inputRecycled > desktopBeforeInk.inputRecycled &&
							state.successfulPresentCount > desktopBeforeInk.successfulPresentCount;
					}), "Desktop owns its ink before entering A", failures);

				const auto beforeInvalidRedo=ProductHost().RuntimeSnapshot();
				PublishProductCommand(Bridge::CommandType::Redo);
				modeSucceeded &= Check(WaitUntil([beforeInvalidRedo]{const auto s=ProductHost().RuntimeSnapshot();return s.redoCommandCount>beforeInvalidRedo.redoCommandCount && s.currentPageHasContent;}),"new ink cancels old Clear redo",failures);

				Bridge::PresentationTarget targetA{};
				targetA.key.bytes[0] = 0xA1;
				targetA.bindingMode = Bridge::SlideBindingMode::StableSlideId;
				targetA.sourceIdentity = "path:c:\\hidden\\a.pptx";
				targetA.presentationName = "a.pptx";
				targetA.provider = "PowerPoint";
				targetA.bindingToken = "PowerPoint:1:101:1";
				targetA.slideIds = { 101 };
				targetA.slideId = 101;
				targetA.totalPages = 1;
				targetA.bindingRevision = 1;
				targetA.sessionRevision = 11;
				Bridge::PresentationTarget targetB = targetA;
				targetB.key.bytes[0] = 0xB2;
				targetB.sourceIdentity = "path:c:\\hidden\\b.pptx";
				targetB.presentationName = "b.pptx";
				targetB.bindingToken = "PowerPoint:1:202:1";
				targetB.slideIds = { 202 };
				targetB.slideId = 202;

				auto waitForPresentation = [&](const Bridge::PresentationTarget& target,
					std::uint64_t targetRevision, bool hasContent, const char* name)
					{
						const bool ready = Check(WaitUntil([target, targetRevision, hasContent]
							{
								const auto state = ProductHost().RuntimeSnapshot();
								return state.workspace == Bridge::Workspace::Presentation &&
									state.currentPageHasContent == hasContent &&
									state.presentationReady &&
									state.presentationReady->key == target.key &&
									state.presentationReady->targetRevision == targetRevision &&
									state.presentationReady->slideId == target.slideId;
							}), name, failures);
						Bridge::PresentationTarget accepted = target;
						accepted.targetRevision = targetRevision;
						return ready && Check(PublishProductPresentationUiReady(
							Bridge::ReadyIdentityFor(accepted)), "explicit hidden page UI commit", failures);
					};

				const auto firstARevision = PublishProductPresentationTarget(targetA);
				modeSucceeded &= Check(firstARevision.has_value(),
					"publish Presentation A", failures);
				if (firstARevision)
					modeSucceeded &= waitForPresentation(targetA, *firstARevision, false,
						"A starts with its independent empty canvas");
				const auto aBeforeInk = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(postContact(HiddenTestContactPhase::Down, 64, 80) &&
					postContact(HiddenTestContactPhase::Move, 112, 104) &&
					postContact(HiddenTestContactPhase::Up, 168, 136),
					"draw ink into Presentation A", failures);
				modeSucceeded &= Check(WaitUntil([aBeforeInk]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.workspace == Bridge::Workspace::Presentation &&
							state.currentPageHasContent &&
							state.contentRevision > aBeforeInk.contentRevision;
					}), "A owns its stored ink", failures);

				const auto beforeSceneStampedClear = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(PublishProductCommand(Bridge::CommandType::Clear) ==
					Bridge::CommandResult::Accepted,
					"queue Clear while A is the command scene", failures);
				PublishProductWorkspace(Bridge::Workspace::Desktop);
				modeSucceeded &= Check(WaitUntil([beforeSceneStampedClear]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.workspace == Bridge::Workspace::Desktop &&
							state.clearCommandCount >
								beforeSceneStampedClear.clearCommandCount &&
							state.currentPageHasContent;
					}), "A Clear executes before Desktop latest state and preserves Desktop ink",
					failures);

				const auto clearedARevision = PublishProductPresentationTarget(targetA);
				modeSucceeded &= Check(clearedARevision.has_value(),
					"re-enter cleared Presentation A", failures);
				if (clearedARevision)
					modeSucceeded &= waitForPresentation(targetA, *clearedARevision, false,
						"A remains empty after scene-stamped Clear");

				PublishProductCommand(Bridge::CommandType::Undo);
				modeSucceeded &= Check(WaitUntil([]{const auto s=ProductHost().RuntimeSnapshot();return s.workspace==Bridge::Workspace::Presentation && s.currentPageHasContent;}),"Presentation Clear Undo restores its boundary",failures);
				PublishProductCommand(Bridge::CommandType::Redo);
				modeSucceeded &= Check(WaitUntil([]{const auto s=ProductHost().RuntimeSnapshot();return s.workspace==Bridge::Workspace::Presentation && !s.currentPageHasContent;}),"Presentation Clear Redo reuses its transaction",failures);
				const auto clearedABeforeInk = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(postContact(HiddenTestContactPhase::Down, 72, 88) &&
					postContact(HiddenTestContactPhase::Move, 120, 112) &&
					postContact(HiddenTestContactPhase::Up, 176, 144),
					"draw new isolated ink into A", failures);
				modeSucceeded &= Check(WaitUntil([clearedABeforeInk]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.workspace == Bridge::Workspace::Presentation &&
							state.currentPageHasContent &&
							state.contentRevision > clearedABeforeInk.contentRevision;
					}), "A accepts new ink after Clear", failures);

				const auto beforeSecondPresentationClear=ProductHost().RuntimeSnapshot();
				PublishProductCommand(Bridge::CommandType::Clear);
				modeSucceeded &= Check(WaitUntil([beforeSecondPresentationClear]{const auto s=ProductHost().RuntimeSnapshot();return s.clearCommandCount>beforeSecondPresentationClear.clearCommandCount && !s.currentPageHasContent;}),"second Presentation Clear creates a newer canvas",failures);
				const auto afterSecondPresentationClear=ProductHost().RuntimeSnapshot();
				PublishProductCommand(Bridge::CommandType::Undo);
				modeSucceeded &= Check(WaitUntil([afterSecondPresentationClear]{const auto s=ProductHost().RuntimeSnapshot();return s.undoCommandCount>afterSecondPresentationClear.undoCommandCount && s.currentPageHasContent;}),"second Presentation Clear restores the previous canvas",failures);
				const auto restoredPreviousPresentationCanvas=ProductHost().RuntimeSnapshot();
				PublishProductCommand(Bridge::CommandType::Undo);
				modeSucceeded &= Check(WaitUntil([restoredPreviousPresentationCanvas]{const auto s=ProductHost().RuntimeSnapshot();return s.undoCommandCount>restoredPreviousPresentationCanvas.undoCommandCount && !s.currentPageHasContent;}),"restored Presentation canvas can undo to empty",failures);
				const auto emptyPreviousPresentationCanvas=ProductHost().RuntimeSnapshot();
				PublishProductCommand(Bridge::CommandType::Undo);
				modeSucceeded &= Check(WaitUntil([emptyPreviousPresentationCanvas]{return ProductHost().RuntimeSnapshot().undoCommandCount>emptyPreviousPresentationCanvas.undoCommandCount;}),"Presentation Undo at restored root is consumed",failures);
				const auto afterBlockedPresentationUndo=ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(!afterBlockedPresentationUndo.currentPageHasContent && afterBlockedPresentationUndo.contentRevision==emptyPreviousPresentationCanvas.contentRevision,"Presentation Undo cannot cross to the canvas before the restored one",failures);
				PublishProductCommand(Bridge::CommandType::Redo);
				modeSucceeded &= Check(WaitUntil([afterBlockedPresentationUndo]{const auto s=ProductHost().RuntimeSnapshot();return s.redoCommandCount>afterBlockedPresentationUndo.redoCommandCount && s.currentPageHasContent;}),"Presentation stroke Redo remains available after boundary restore",failures);

				std::optional<HiddenPresentationFile> beforeContinuation;
				modeSucceeded &= Check(WaitUntil([&]
				{
					beforeContinuation = ReadHiddenPresentationFile(options.autoSaveRoot, targetA);
					return beforeContinuation.has_value();
				}), "capture the current A file before continuation writes", failures);
				modeSucceeded &= exerciseClearContinuation("Presentation", [&](bool canonicalRootJustRestored)
				{
					const auto other = PublishProductPresentationTarget(targetB);
					if (!other || !waitForPresentation(targetB, *other, false,
						"continuation parks A while B stays isolated")) return false;
					if (!Check(WaitUntil([&]
					{
						const auto saved = ProductHost().HiddenPersistenceSnapshot();
						if (!saved || !commandPersistenceBaseline) return false;
						const auto accepted = saved->presentationAccepted - commandPersistenceBaseline->presentationAccepted;
						const auto committed = saved->presentationCommitted - commandPersistenceBaseline->presentationCommitted;
						const auto loaded = saved->presentationLoaded - commandPersistenceBaseline->presentationLoaded;
						const auto merged = saved->presentationMerged - commandPersistenceBaseline->presentationMerged;
						const auto failed = saved->presentationFailed - commandPersistenceBaseline->presentationFailed;
						const auto canceled = saved->presentationCanceled - commandPersistenceBaseline->presentationCanceled;
						return accepted == committed + loaded + merged + failed + canceled &&
							committed != 0 && loaded != 0 && failed == 0 && canceled == 0;
					}), "continuation persistence requests reach their terminal states", failures)) return false;
					// 停放是真实保存点。只接受此后追加的 A 根版本，未登记的结束页保持稀疏。
					if (canonicalRootJustRestored && !Check(WaitUntil([&]
					{
						const auto file = ReadHiddenPresentationFile(options.autoSaveRoot, targetA);
						if (!file || !beforeContinuation || file->path != beforeContinuation->path ||
							file->read.validPrefixLength <= beforeContinuation->read.validPrefixLength) return false;
						const auto& canvases = file->read.document->canvases;
						if (canvases.size() != 1) return false;
						const auto& canvas = canvases.front();
						return canvas.slideId == targetA.slideId && canvas.pageIndex == 0 && canvas.pageNumber == 1 &&
							draw3::uink::EffectiveUInkBinding(canvas) == 0 &&
							draw3::uink::EffectiveUInkPageKind(canvas) == 0 && canvas.content.size() == 2 &&
							std::all_of(canvas.content.begin(), canvas.content.end(), [](const auto& item)
							{ return std::holds_alternative<draw3::uink::UInkInk>(item); });
					}), "parked continuation canonical root is durable and blank end page has no record", failures)) return false;
					if (!Check(!ProductHost().RuntimeSnapshot().canUndo,
						"new empty Presentation page has no synthetic Clear undo", failures)) return false;
					const auto returned = PublishProductPresentationTarget(targetA);
					return returned && waitForPresentation(targetA, *returned, true,
						"continuation returns to warm A without losing its stroke and Clear redo");
				});
				const auto firstBRevision = PublishProductPresentationTarget(targetB);
				modeSucceeded &= Check(firstBRevision.has_value(),
					"switch directly from A to B", failures);
				if (firstBRevision)
					modeSucceeded &= waitForPresentation(targetB, *firstBRevision, false,
						"B does not inherit A ink and publishes B ready identity");
				const auto returnARevision = PublishProductPresentationTarget(targetA);
				modeSucceeded &= Check(returnARevision.has_value(),
					"switch directly from B back to A", failures);
				if (returnARevision)
					modeSucceeded &= waitForPresentation(targetA, *returnARevision, true,
						"A restores its own ink and exact ready revision after B");

				// 真实绘制线程：一直按住旧页，仍须完成新页 Present，但等 UI ack 后才接收新 Down。
				Bridge::PresentationTarget boundary = targetA;
				boundary.key.bytes[0] = 0xC3;
				boundary.sourceIdentity = "path:c:\\hidden\\boundary.pptx";
				boundary.slideIds = { 301, 302, 303 };
				boundary.slideId = 301;
				boundary.totalPages = 3;
				boundary.sessionRevision = 21;
				const auto boundaryFirst = PublishProductPresentationTarget(boundary);
				if (boundaryFirst)
				{
					modeSucceeded &= waitForPresentation(boundary, *boundaryFirst, false, "boundary page begins empty");
					boundary.targetRevision = *boundaryFirst;
					const auto oldIdentity = Bridge::ReadyIdentityFor(boundary);
					const auto beforeHeld = ProductHost().RuntimeSnapshot();
					postContact(HiddenTestContactPhase::Down, 48, 52);
					postContact(HiddenTestContactPhase::Move, 112, 72);
					modeSucceeded &= Check(WaitUntil([beforeHeld]
					{
						const auto p = ProductHost().RuntimeSnapshot().pen;
						return p.active && p.strokeId > beforeHeld.pen.strokeId && p.inputSequence > 2;
					}), "old page has an accepted still-down stroke", failures);
					boundary.pageIndex = 1; boundary.slideId = 302;
					const auto pageTwo = PublishProductPresentationTarget(boundary);
					if (pageTwo)
					{
						boundary.targetRevision = *pageTwo;
						const auto secondIdentity = Bridge::ReadyIdentityFor(boundary);
						modeSucceeded &= Check(WaitUntil([secondIdentity]
						{
							const auto state = ProductHost().RuntimeSnapshot();
							return state.presentationReady == secondIdentity && !state.currentPageHasContent &&
								!state.presentationInputReady && !state.pen.active;
						}), "held contact seals without Up and canvas ready waits for UI", failures);
						modeSucceeded &= Check(!PublishProductPresentationUiReady(oldIdentity), "late old-page UI ack is rejected", failures);
						modeSucceeded &= Check(PublishProductPresentationUiReady(secondIdentity) &&
							ProductHost().RuntimeSnapshot().presentationInputReady, "matching UI ack opens new input", failures);
						postContact(HiddenTestContactPhase::Move, 240, 190);
						postContact(HiddenTestContactPhase::Up, 260, 200);
						modeSucceeded &= Check(WaitUntil([beforeHeld]
						{
							const auto state = ProductHost().RuntimeSnapshot();
							return state.inputRecycled > beforeHeld.inputRecycled && !state.currentPageHasContent;
						}), "old Move and Up cannot write on the new page", failures);
						postContact(HiddenTestContactPhase::Down, 52, 92);
						postContact(HiddenTestContactPhase::Move, 100, 112);
						postContact(HiddenTestContactPhase::Up, 160, 132);
						modeSucceeded &= Check(WaitUntil([] { return ProductHost().RuntimeSnapshot().currentPageHasContent; }),
							"fresh Down after UI ack writes new page", failures);
						boundary.pageIndex = 2; boundary.slideId = 303;
						PublishProductPresentationTarget(boundary);
						boundary.pageIndex = 0; boundary.slideId = 301;
						const auto rapid = PublishProductPresentationTarget(boundary);
						modeSucceeded &= Check(!PublishProductPresentationUiReady(secondIdentity), "rapid-target late ack cannot reopen an old page", failures);
						if (rapid)
						{
							modeSucceeded &= waitForPresentation(boundary, *rapid, true, "rapid return restores sealed old-page stroke");
							boundary.targetRevision = *rapid;
							const auto current = Bridge::ReadyIdentityFor(boundary);
							modeSucceeded &= Check(SetProductPresentationInputSuspended(current, true) &&
								!PublishProductPresentationUiReady(current) && !ProductHost().RuntimeSnapshot().presentationInputReady,
								"end or unknown state suspends input without dropping the accepted page", failures);
							modeSucceeded &= Check(!SetProductPresentationInputSuspended(secondIdentity, false) &&
								SetProductPresentationInputSuspended(current, false) && !ProductHost().RuntimeSnapshot().presentationInputReady &&
								PublishProductPresentationUiReady(current) && ProductHost().RuntimeSnapshot().presentationInputReady,
								"current identity and a fresh UI commit resume suspended input", failures);
						}
					}
					const auto parkedB = PublishProductPresentationTarget(targetB);
					if (parkedB) modeSucceeded &= waitForPresentation(targetB, *parkedB, false, "park dirty boundary document at B");
					boundary.slideIds = { 303, 301, 302 };
					boundary.pageIndex = 1; boundary.slideId = 301;
					++boundary.sessionRevision;
					const auto reordered = PublishProductPresentationTarget(boundary);
					if (reordered) modeSucceeded &= waitForPresentation(boundary, *reordered, true,
						"warm slot reorders with its old SlideIDs before replacing target");
					boundary.pageIndex = 0; boundary.slideId = 303;
					const auto blankReordered = PublishProductPresentationTarget(boundary);
					if (blankReordered) modeSucceeded &= waitForPresentation(boundary, *blankReordered, false,
						"warm topology maps the empty SlideID instead of old ordinal ink");
				}

				Bridge::ProductState whiteboardState;whiteboardState.workspace=Bridge::Workspace::Whiteboard;whiteboardState.tool=Bridge::Tool::Pen;whiteboardState.selectionMode=false;
				PublishProductState(whiteboardState);
				const auto beforeWhiteboardCanvas = ProductHost().RuntimeSnapshot();
				PublishProductWorkspace(Bridge::Workspace::Whiteboard);
				const auto adoptWhiteboardStyle = []
				{
					const auto state = ProductHost().RuntimeSnapshot();
					auto desired = ProductHost().ProductBridge().Snapshot();
					const auto& token = state.whiteboardStyle;
					// 本 fixture 没有真实 Bar 业务循环；只对同代/同页/同色且已成功呈现的样式走正式回执。
					if (desired.workspace == Bridge::Workspace::Whiteboard && !state.whiteboardLoadPending &&
						DrawpadPresentationReady(desired, state) && token.hostGeneration != 0 && token.serial != 0 &&
						token.hostGeneration == state.hostGeneration && token.generation == state.whiteboardGeneration &&
						token.generation != 0 && token.page == state.currentPageIndex &&
						token.backgroundRgb == state.whiteboardTheme.backgroundRgb && desired.whiteboardStyle != token)
					{
						desired.whiteboardStyle = token;
						PublishProductState(desired);
					}
					return state; // 新回执仍须下一次由 Host 消费，不能在本次采样伪造准入。
				};
				modeSucceeded &= Check(WaitUntil([&]
				{
					const auto state = adoptWhiteboardStyle();
					return state.workspace == Bridge::Workspace::Whiteboard && state.presentationInputReady &&
						!state.whiteboardLoadPending && DrawpadPresentationReady(whiteboardState, state);
				}), "switch to hidden whiteboard with a matching adopted style", failures);
				// C3c：控制器发布的当前画布内容身份（不含 HWND）跟随工作区切换，并与就绪页一致。
				modeSucceeded &= Check(WaitUntil([&]
				{
					const auto state = ProductHost().RuntimeSnapshot();
					const auto& canvas = state.activeCanvas;
					return state.canvasViewRevision > beforeWhiteboardCanvas.canvasViewRevision &&
						canvas.workspace == Bridge::Workspace::Whiteboard && canvas.canvasAvailable &&
						canvas.pageIndex == state.currentPageIndex &&
						canvas.workspaceGuid != beforeWhiteboardCanvas.activeCanvas.workspaceGuid &&
						canvas.workspaceGuid != std::array<std::uint8_t, 16>{} &&
						canvas.pageGuid != std::array<std::uint8_t, 16>{};
				}), "active canvas identity follows the whiteboard switch", failures);
				modeSucceeded &= CheckHiddenControllerMousePan(drawpad, viewportObservation, failures);
				// 真实 Controller/Host 切页：同布尔内容也必须取得新版本，旧页成功帧不能冒充就绪。
				const auto firstWhiteboardPage = ProductHost().RuntimeSnapshot().currentPageIndex;
				const auto switchWhiteboardPage = [&](Bridge::CommandType type, std::size_t page,
					bool hasContent, const char* name)
				{
					const auto before = ProductHost().RuntimeSnapshot();
					if (!Check(PublishProductCommand(type) == Bridge::CommandResult::Accepted,
						"whiteboard page command accepted", failures)) return false;
					if (!Check(WaitUntil([before, page, hasContent, whiteboardState, adoptWhiteboardStyle]
					{
						const auto state = adoptWhiteboardStyle();
						return state.currentPageIndex == page && !state.whiteboardLoadPending && state.presentationInputReady &&
							state.currentPageHasContent == hasContent &&
							state.contentRevision > before.contentRevision &&
							DrawpadPresentationReady(whiteboardState, state);
					}), name, failures)) return false;
					// C3c：同工作区翻页也换内容身份：页序号跟随、页 GUID 改变、修订推进，工作区 GUID 不变。
					const bool identityFollows = Check(WaitUntil([before, page]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						const auto& canvas = state.activeCanvas;
						return state.canvasViewRevision != before.canvasViewRevision &&
							canvas.workspace == Bridge::Workspace::Whiteboard && canvas.canvasAvailable &&
							canvas.pageIndex == page && canvas.pageGuid != before.activeCanvas.pageGuid &&
							canvas.workspaceGuid == before.activeCanvas.workspaceGuid;
					}), "active canvas identity follows the whiteboard page", failures);
					auto stale = ProductHost().RuntimeSnapshot();
					stale.presentedContentRevision = before.presentedContentRevision;
					return Check(!DrawpadPresentationReady(whiteboardState, stale),
						"whiteboard rejects the previous page presented content proof", failures) && identityFollows;
				};
				modeSucceeded &= switchWhiteboardPage(Bridge::CommandType::NextPage,
					firstWhiteboardPage + 1, false, "empty whiteboard pages advance content revision");
				postContact(HiddenTestContactPhase::Down,70,80);postContact(HiddenTestContactPhase::Move,110,100);postContact(HiddenTestContactPhase::Up,150,120);
				modeSucceeded &= Check(WaitUntil([]{return ProductHost().RuntimeSnapshot().currentPageHasContent;}),"whiteboard has independent ink",failures);
				modeSucceeded &= switchWhiteboardPage(Bridge::CommandType::PreviousPage,
					firstWhiteboardPage, false, "whiteboard returns to its first empty page");
				postContact(HiddenTestContactPhase::Down,90,90);postContact(HiddenTestContactPhase::Move,130,110);postContact(HiddenTestContactPhase::Up,170,130);
				modeSucceeded &= Check(WaitUntil([]{return ProductHost().RuntimeSnapshot().currentPageHasContent;}),
					"first whiteboard page has independent ink", failures);
				modeSucceeded &= switchWhiteboardPage(Bridge::CommandType::NextPage,
					firstWhiteboardPage + 1, true, "nonempty whiteboard pages advance content revision");

				// 暖页：物理 Up 尚未到达就完成封口、切页和真实 ready；旧尾事件不能污染新页。
				const auto waitWhiteboardInputReady = [whiteboardState, adoptWhiteboardStyle](std::size_t page)
				{
					return WaitUntil([whiteboardState, page, adoptWhiteboardStyle]
					{
						const auto state = adoptWhiteboardStyle();
						return state.currentPageIndex == page && !state.whiteboardLoadPending &&
							!state.commandScenePending && state.presentationInputReady && !state.pen.active &&
							DrawpadPresentationReady(whiteboardState, state);
					}, 60s);
				};
				const auto warmHeld = ProductHost().RuntimeSnapshot();
				postContact(HiddenTestContactPhase::Down, 62, 76);
				postContact(HiddenTestContactPhase::Move, 124, 108);
				modeSucceeded &= Check(WaitUntil([warmHeld]
				{
					const auto pen = ProductHost().RuntimeSnapshot().pen;
					return pen.active && pen.strokeId > warmHeld.pen.strokeId && pen.inputSequence > 2;
				}), "whiteboard warm-page command starts with accepted still-down ink", failures);
				const auto beforeWarm = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(PublishProductCommand(Bridge::CommandType::NextPage) == Bridge::CommandResult::Accepted,
					"whiteboard still-down Next accepted", failures);
				modeSucceeded &= Check(waitWhiteboardInputReady(firstWhiteboardPage + 2),
					"whiteboard warm page seals and becomes ready without physical Up", failures);
				modeSucceeded &= Check(!ProductHost().RuntimeSnapshot().currentPageHasContent,
					"whiteboard warm target starts empty after the sealed old-page stroke", failures);
				const auto warmReady = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(warmReady.nextPageCommandCount == beforeWarm.nextPageCommandCount + 1,
					"whiteboard warm page processes the original Next exactly once", failures);
				postContact(HiddenTestContactPhase::Move, 220, 180);
				postContact(HiddenTestContactPhase::Up, 236, 196);
				modeSucceeded &= Check(WaitUntil([beforeWarm]
				{
					return ProductHost().RuntimeSnapshot().inputRecycled > beforeWarm.inputRecycled;
				}), "whiteboard warm-page old Move and Up reach terminal isolation", failures);
				modeSucceeded &= Check(!ProductHost().RuntimeSnapshot().currentPageHasContent &&
					ProductHost().RuntimeSnapshot().contentRevision == warmReady.contentRevision,
					"whiteboard warm target is unchanged by old Move and Up", failures);
				postContact(HiddenTestContactPhase::Down, 56, 84);
				postContact(HiddenTestContactPhase::Move, 112, 116);
				postContact(HiddenTestContactPhase::Up, 168, 148);
				modeSucceeded &= Check(WaitUntil([warmReady]
				{
					const auto state = ProductHost().RuntimeSnapshot();
					return state.currentPageHasContent && state.contentRevision > warmReady.contentRevision;
				}), "whiteboard warm ready accepts a fresh Down", failures);

				// 离页保存使目标成为冷页：加载期间保持关闸，严格恢复并 Present 后才重新接受输入。
				const auto coldHeld = ProductHost().RuntimeSnapshot();
				postContact(HiddenTestContactPhase::Down, 68, 82);
				postContact(HiddenTestContactPhase::Move, 132, 114);
				modeSucceeded &= Check(WaitUntil([coldHeld]
				{
					const auto pen = ProductHost().RuntimeSnapshot().pen;
					return pen.active && pen.strokeId > coldHeld.pen.strokeId && pen.inputSequence > 2;
				}), "whiteboard cold-page command starts with accepted still-down ink", failures);
				const auto beforeCold = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(PublishProductCommand(Bridge::CommandType::PreviousPage) == Bridge::CommandResult::Accepted,
					"whiteboard still-down Previous accepted", failures);
				// 不依赖短暂的 loading 采样窗口：旧尾事件直接进入真实命令/输入队列。
				postContact(HiddenTestContactPhase::Move, 226, 184);
				postContact(HiddenTestContactPhase::Up, 242, 200);
				modeSucceeded &= Check(waitWhiteboardInputReady(firstWhiteboardPage + 1),
					"whiteboard cold page opens only after strict load and real Present", failures);
				const auto coldReady = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(coldReady.previousPageCommandCount == beforeCold.previousPageCommandCount + 1,
					"whiteboard cold page processes the original Previous exactly once", failures);
				modeSucceeded &= Check(WaitUntil([beforeCold]
				{
					return ProductHost().RuntimeSnapshot().inputRecycled > beforeCold.inputRecycled;
				}), "whiteboard cold-page old Move and Up reach terminal isolation", failures);
				modeSucceeded &= Check(ProductHost().RuntimeSnapshot().pen.strokeId == beforeCold.pen.strokeId &&
					ProductHost().RuntimeSnapshot().contentRevision == coldReady.contentRevision,
					"whiteboard cold target rejects old Move and Up without creating a stroke", failures);
				const auto beforeColdFresh = ProductHost().RuntimeSnapshot();
				postContact(HiddenTestContactPhase::Down, 60, 88);
				postContact(HiddenTestContactPhase::Move, 116, 120);
				postContact(HiddenTestContactPhase::Up, 172, 152);
				modeSucceeded &= Check(WaitUntil([beforeColdFresh]
				{
					const auto state = ProductHost().RuntimeSnapshot();
					return state.inputRecycled > beforeColdFresh.inputRecycled &&
						state.pen.strokeId > beforeColdFresh.pen.strokeId;
				}), "whiteboard cold ready accepts a fresh Down", failures);

				// 第一页 Previous 是真实 no-op 终态，也必须补原页 ready，不能遗留 commandScenePending。
				modeSucceeded &= switchWhiteboardPage(Bridge::CommandType::PreviousPage,
					firstWhiteboardPage, true, "whiteboard returns to first page before no-op boundary");
				const auto beforeNoop = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(PublishProductCommand(Bridge::CommandType::PreviousPage) == Bridge::CommandResult::Accepted,
					"whiteboard first-page Previous accepted as a no-op", failures);
				modeSucceeded &= Check(WaitUntil([beforeNoop, whiteboardState]
				{
					const auto state = ProductHost().RuntimeSnapshot();
					return state.previousPageCommandCount > beforeNoop.previousPageCommandCount &&
						!state.commandScenePending && state.presentationInputReady &&
						DrawpadPresentationReady(whiteboardState, state);
				}), "whiteboard first-page Previous acknowledges unchanged scene and reopens input", failures);
				const auto beforeNoopFresh = ProductHost().RuntimeSnapshot();
				postContact(HiddenTestContactPhase::Down, 64, 92);
				postContact(HiddenTestContactPhase::Move, 120, 124);
				postContact(HiddenTestContactPhase::Up, 176, 156);
				modeSucceeded &= Check(WaitUntil([beforeNoopFresh]
				{
					const auto state = ProductHost().RuntimeSnapshot();
					return state.inputRecycled > beforeNoopFresh.inputRecycled &&
						state.pen.strokeId > beforeNoopFresh.pen.strokeId;
				}), "whiteboard first-page no-op does not lock the next stroke", failures);
				modeSucceeded &= switchWhiteboardPage(Bridge::CommandType::NextPage,
					firstWhiteboardPage + 1, true, "whiteboard resumes the second page after immediate-boundary regressions");
				PublishProductCommand(Bridge::CommandType::Clear);
				modeSucceeded &= Check(WaitUntil([]{return !ProductHost().RuntimeSnapshot().currentPageHasContent;}),"whiteboard Clear empties annotation",failures);
				PublishProductCommand(Bridge::CommandType::Undo);
				modeSucceeded &= Check(WaitUntil([]{return ProductHost().RuntimeSnapshot().currentPageHasContent;}),"whiteboard Clear Undo restores annotation",failures);
				PublishProductCommand(Bridge::CommandType::Redo);
				modeSucceeded &= Check(WaitUntil([]{return !ProductHost().RuntimeSnapshot().currentPageHasContent;}),"whiteboard Clear Redo reapplies transaction",failures);

				// 最近笔类仅由正常结束的实际笔划更新；命令、翻页和取消均不得覆盖。
				modeSucceeded &= Check(ProductHost().RuntimeSnapshot().completedStrokeKind ==
					Bridge::CompletedStrokeKind::Drawing,
					"Clear Undo Redo preserve the last completed drawing kind", failures);
				auto kindState = whiteboardState;
				kindState.tool = Bridge::Tool::SolidLine;
				PublishProductState(kindState);
				std::this_thread::sleep_for(40ms);
				const auto beforeShape = ProductHost().RuntimeSnapshot();
				postContact(HiddenTestContactPhase::Down, 80, 72);
				postContact(HiddenTestContactPhase::Move, 136, 104);
				postContact(HiddenTestContactPhase::Up, 192, 136);
				modeSucceeded &= Check(WaitUntil([beforeShape]
				{
					const auto state = ProductHost().RuntimeSnapshot();
					return state.inputRecycled > beforeShape.inputRecycled &&
						state.completedStrokeKind == Bridge::CompletedStrokeKind::Shape;
				}), "completed shape updates the last stroke kind", failures);
				kindState.tool = Bridge::Tool::Laser;
				PublishProductState(kindState);
				std::this_thread::sleep_for(40ms);
				const auto beforeLaser = ProductHost().RuntimeSnapshot();
				postContact(HiddenTestContactPhase::Down, 88, 80);
				postContact(HiddenTestContactPhase::Move, 144, 112);
				postContact(HiddenTestContactPhase::Up, 200, 144);
				modeSucceeded &= Check(WaitUntil([beforeLaser]
				{
					const auto state = ProductHost().RuntimeSnapshot();
					return state.inputRecycled > beforeLaser.inputRecycled &&
						state.completedStrokeKind == Bridge::CompletedStrokeKind::Drawing;
				}), "completed laser maps to the drawing kind", failures);
				kindState.tool = Bridge::Tool::SolidLine;
				PublishProductState(kindState);
				std::this_thread::sleep_for(40ms);
				const auto beforeCancelledShape = ProductHost().RuntimeSnapshot();
				postContact(HiddenTestContactPhase::Down, 96, 88);
				postContact(HiddenTestContactPhase::Move, 152, 120);
				postContact(HiddenTestContactPhase::Cancelled, 208, 152);
				modeSucceeded &= Check(WaitUntil([beforeCancelledShape]
				{
					const auto state = ProductHost().RuntimeSnapshot();
					return state.inputRecycled > beforeCancelledShape.inputRecycled;
				}), "cancelled shape retires on the drawing thread", failures);
				modeSucceeded &= Check(ProductHost().RuntimeSnapshot().completedStrokeKind ==
					Bridge::CompletedStrokeKind::Drawing,
					"cancelled stroke does not update the last completed kind", failures);
				const auto beforeResize = ProductHost().RuntimeSnapshot();
				const RECT resizedBounds{ 44, 56, 428, 312 };
				modeSucceeded &= Check(service.SetBounds(Inkeys::Window::WindowRole::Drawpad,
					resizedBounds), "Window Service resize request", failures);
				modeSucceeded &= Check(WaitUntil([beforeResize]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.resizeCount > beforeResize.resizeCount &&
							state.committedWidth == 384 && state.committedHeight == 256 &&
							state.successfulPresentCount > beforeResize.successfulPresentCount;
					}), "resize rebuilt and presented real Draw3 resources", failures);
				RECT presentationBounds = {};
				GetWindowRect(presentation, &presentationBounds);
				modeSucceeded &= Check(presentationBounds.left == resizedBounds.left &&
					presentationBounds.top == resizedBounds.top &&
					presentationBounds.right - presentationBounds.left == 384 &&
					presentationBounds.bottom - presentationBounds.top == 256,
					"resize keeps selection ULW bounds synchronized", failures);
				modeSucceeded &= CheckPenDwellAndResume(drawpad, failures);
				modeSucceeded &= CheckPenPhysicalRelease(drawpad, failures);
			}

			if (exerciseUlwDirtyRect)
			{
				snapshot = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(snapshot.presentationMode ==
					HostPresentationMode::UlwDirtyRect &&
					snapshot.ulwTransparentFullFrameVerified &&
					snapshot.ulwPremultipliedAlphaFailureCount == 0,
					"ULW full frame is transparent premultiplied BGRA", failures);
				Bridge::ProductState eraserState{};
				eraserState.tool = Bridge::Tool::FixedEraser;
				eraserState.selectionMode = false;
				PublishProductState(eraserState);
				const auto beforeDirtyPresent = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(PostMessageW(drawpad, WM_MOUSEMOVE, 0,
					MAKELPARAM(96, 80)) != FALSE,
					"post hidden cursor message without SendInput", failures);
				// ULW 异步读回会把节流帧的脏区累计到空闲前提交，那一路不计入 dirty-rect present；
				// 橡皮移动按帧间隔分几次发送，保证有帧在 Present 内真正提交脏矩形。
				bool ulwContactPosted = PostMessageW(drawpad, kDraw3HiddenTestContactMessage,
					static_cast<WPARAM>(HiddenTestContactPhase::Down), MAKELPARAM(96, 80)) != FALSE;
				for (int step = 1; step <= 6; ++step)
				{
					std::this_thread::sleep_for(16ms);
					ulwContactPosted &= PostMessageW(drawpad, kDraw3HiddenTestContactMessage,
						static_cast<WPARAM>(HiddenTestContactPhase::Move),
						MAKELPARAM(96 + step * 8, 80 + step * 5)) != FALSE;
				}
				ulwContactPosted &= PostMessageW(drawpad, kDraw3HiddenTestContactMessage,
					static_cast<WPARAM>(HiddenTestContactPhase::Up), MAKELPARAM(144, 112)) != FALSE;
				modeSucceeded &= Check(ulwContactPosted,
					"post ULW dirty contact through Drawpad mailbox", failures);
				modeSucceeded &= Check(WaitUntil([beforeDirtyPresent]
					{
						const auto state = ProductHost().RuntimeSnapshot();
						return state.partialPresentCount > beforeDirtyPresent.partialPresentCount &&
							state.ulwDirtyRectPresentCount > beforeDirtyPresent.ulwDirtyRectPresentCount;
					}), "ULW used a real dirty-rect present", failures);
				snapshot = ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(snapshot.ulwPremultipliedAlphaFailureCount == 0 &&
					snapshot.lastDirtyRect.right > snapshot.lastDirtyRect.left &&
					snapshot.lastDirtyRect.bottom > snapshot.lastDirtyRect.top,
					"ULW dirty pixels remain premultiplied", failures);
			}


			if(exerciseEraser)
			{
				Bridge::ProductState speedState{};
				speedState.tool=Bridge::Tool::SpeedEraser;
				speedState.selectionMode=false;
				PublishProductState(speedState);
				const auto mouseContact=[&](HiddenTestContactPhase phase,int x,int y)
				{
					return PostMessageW(drawpad,kDraw3HiddenTestContactMessage,
						static_cast<WPARAM>(phase)|kHiddenTestMouseFlag,MAKELPARAM(x,y))!=FALSE;
				};
				modeSucceeded &= Check(mouseContact(HiddenTestContactPhase::Hover,60,80),"mouse fine hover input",failures);
				modeSucceeded &= Check(WaitUntil([]
				{
					const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.preview && d.effectiveDiameterDip<=16.1f && d.cursorDiameterPx>0;
				},3s),"real no-Move mouse hover reaches minimum",failures);
				modeSucceeded &= Check(mouseContact(HiddenTestContactPhase::Down,60,80),"DIP speed eraser down",failures);
				modeSucceeded &= Check(WaitUntil([]{return ProductHost().RuntimeSnapshot().eraser.active;}),
					"actual eraser diagnostic becomes active",failures);
				modeSucceeded &= Check(ProductHost().RuntimeSnapshot().eraser.effectiveDiameterDip<=16.2f,
					"actual Down inherits fine hover without growing",failures);
				float fineMin=1000,fineMax=0;
				for(int i=1;i<=18;++i)
				{
					mouseContact(HiddenTestContactPhase::Move,60+i,80);
					std::this_thread::sleep_for(i%2?80ms:120ms);
					const auto d=ProductHost().RuntimeSnapshot().eraser;
					fineMin=(std::min)(fineMin,d.effectiveDiameterDip);fineMax=(std::max)(fineMax,d.effectiveDiameterDip);
					modeSucceeded &= Check(d.fine.held && d.effectiveDiameterDip<=16.5f &&
						std::abs(d.cursorDiameterPx-d.nextRadiusPx*2)<0.01f,
						"real sparse one-pixel mouse moves retain fine cursor and accepted radius",failures);
				}
				std::fprintf(stderr,"[FineIngress] mode=%u peakToPeakDIP=%g maxDIP=%g\n",
					static_cast<unsigned>(requiredMode),fineMax-fineMin,fineMax);
				int lastX=60;
				for(int i=0;i<80;++i)
				{
					lastX=(i%2)?60:250;
					mouseContact(HiddenTestContactPhase::Move,lastX,80);
					std::this_thread::sleep_for(20ms);
				}
				const auto large=ProductHost().RuntimeSnapshot();
				std::fprintf(stderr,"[EraserProbe] large active=%d device=%u dip=%.2f cursor=%.2f speed=%.2f evidence=%.3f points=%llu idle=%.3f\n",
					large.eraser.active,large.eraser.inputType,large.eraser.effectiveDiameterDip,
					large.eraser.cursorDiameterPx,large.eraser.speed,large.eraser.evidenceSeconds,
					static_cast<unsigned long long>(large.eraser.realPointCount),large.eraser.idleSeconds);

				modeSucceeded &= Check(large.eraser.cursorDiameterPx>large.eraser.dpiX/96*70 &&
					large.eraser.effectiveDiameterDip>70,"actual contact cursor reaches sweep size",failures);
				// 完全停止所有Move，包括光标消息；只让真实绘制线程的时钟运行。
				modeSucceeded &= Check(WaitUntil([]
				{
					const auto s=ProductHost().RuntimeSnapshot();
					return s.eraser.active &&
						s.eraser.idleSeconds>=1.0 && s.eraser.cursorDiameterPx>0 &&
						s.eraser.cursorDiameterPx<=s.eraser.dpiX/96*18 &&
						s.eraser.nextRadiusPx<=s.eraser.dpiX/96*9.0f;
				},4s),"no Move: final contact cursor and next geometry visibly shrink",failures);
				const auto quiet=ProductHost().RuntimeSnapshot();
				// 已观测到实际 idle 后再锁存无输入基线；PostMessage 只保证进入 owner 队列。
				const auto moveCount=quiet.inputMovePublished;
				const auto pointCount=quiet.eraser.realPointCount;
				modeSucceeded &= Check(quiet.eraser.historyRadiusPx>quiet.eraser.nextRadiusPx*1.5f,
					"idle preserves historical width",failures);
				modeSucceeded &= Check(WaitUntil([]
				{
					return ProductHost().RuntimeSnapshot().eraser.effectiveDiameterDip<=16.001f;
				},3s),"effective size settles at exact minimum",failures);
				const auto stopped=ProductHost().RuntimeSnapshot().eraser.frameSequence;
				std::this_thread::sleep_for(250ms);
				const auto settled=ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(settled.inputMovePublished==moveCount &&
					settled.eraser.realPointCount==pointCount,
					"idle does not submit fake points after settling",failures);
				modeSucceeded &= Check(std::abs(settled.eraser.historyRadiusPx-quiet.eraser.historyRadiusPx)<0.001f,
					"idle does not rewrite historical width after settling",failures);
				modeSucceeded &= Check(settled.eraser.frameSequence<=stopped+2,
					"settled held eraser stops idle frames",failures);
				modeSucceeded &= Check(mouseContact(HiddenTestContactPhase::Move,lastX+4,84),
					"resume with one short real Move",failures);
				modeSucceeded &= Check(WaitUntil([moveCount]
				{
					const auto s=ProductHost().RuntimeSnapshot();
					return s.inputMovePublished>moveCount && s.eraser.resumedWithAnchor &&
						s.eraser.resumedMaxRadiusPx<=s.eraser.dpiX/96*10 &&
						s.eraser.resumedBottom-s.eraser.resumedTop<=s.eraser.dpiY/96*22+10;
				}),"resumed actual geometry footprint has no old large-radius tail",failures);
				modeSucceeded &= Check(CheckSizeBoundaryFile(ProductHost().RuntimeSnapshot().eraser, eraserRoot.path),
					"actual size-boundary points survive UInk save/read/import",failures);
				mouseContact(HiddenTestContactPhase::Up,lastX+4,84);
				modeSucceeded &= Check(WaitUntil([]{return !ProductHost().RuntimeSnapshot().eraser.active;}),
					"speed eraser up finishes normally",failures);
				const auto beforeUndo=ProductHost().RuntimeSnapshot();
				PublishProductCommand(Bridge::CommandType::Undo);
				modeSucceeded &= Check(WaitUntil([beforeUndo]{return ProductHost().RuntimeSnapshot().undoCommandCount>beforeUndo.undoCommandCount;}),
					"size-break stroke supports real Undo",failures);
				PublishProductCommand(Bridge::CommandType::Redo);
				modeSucceeded &= Check(WaitUntil([beforeUndo]{return ProductHost().RuntimeSnapshot().redoCommandCount>beforeUndo.redoCommandCount;}),
					"size-break stroke supports real Redo",failures);

				const auto postSource=[&](HiddenTestContactPhase phase,WPARAM flags,int x=80,int y=100)
				{return PostMessageW(drawpad,kDraw3HiddenTestContactMessage,static_cast<WPARAM>(phase)|flags,MAKELPARAM(x,y))!=FALSE;};
				SpeedEraser::DevelopmentOptions development;development.diagnostics=true;
				ProductHost().SetEraserDevelopmentOptions(development);
				for(const auto flags:{kHiddenTestExternalPenFlag,kHiddenTestIntegratedPenFlag,kHiddenTestTouchFlag,WPARAM{0}})
				{
					postSource(HiddenTestContactPhase::Down,flags);
					const auto expected=flags==kHiddenTestIntegratedPenFlag?SpeedEraser::ResponseModel::ScreenPenHybrid:
						flags==kHiddenTestTouchFlag?SpeedEraser::ResponseModel::DirectTouch:SpeedEraser::ResponseModel::IndirectDip;
					modeSucceeded &= Check(WaitUntil([expected,flags]
					{
						const auto d=ProductHost().RuntimeSnapshot().eraser;
						return d.active && d.response==expected && d.inputType==(flags==kHiddenTestTouchFlag?0u:1u);
					}),"actual pen/touch identity routes through the selected response",failures);
					if(expected==SpeedEraser::ResponseModel::DirectTouch ||
						expected==SpeedEraser::ResponseModel::ScreenPenHybrid)
						modeSucceeded &= Check(WaitUntil([expected]{const auto d=ProductHost().RuntimeSnapshot().eraser;
							return d.active && std::abs(d.evidenceStartSeconds-0.080)<0.001 &&
								std::abs(d.evidenceFullSeconds-(expected==SpeedEraser::ResponseModel::DirectTouch?0.180:0.200))<0.001 &&
								std::abs(d.growthTauSeconds-(expected==SpeedEraser::ResponseModel::DirectTouch?0.220:0.200))<0.001 &&
								std::abs(d.evidenceCapDiameterDip-d.sizes.standardDiameterDip)<0.01f;}),
							"real Touch/ScreenPen Down reports new growth evidence parameters without precharged size",failures);
					modeSucceeded &= Check(WaitUntil([flags]{const auto d=ProductHost().RuntimeSnapshot().eraser;
						return d.inputContact && d.inputPositionValid && d.contactId==d.inputSource.cursorId &&
							d.contactGeneration!=0 && std::abs(d.inputCanvasXpx-80)<0.01f &&
							std::abs(d.inputCanvasYpx-100)<0.01f &&
							(flags!=kHiddenTestTouchFlag || (d.cursorVisible &&
								std::abs(d.cursorCanvasXpx-80)<0.01f && std::abs(d.cursorCanvasYpx-100)<0.01f));}),
						"diagnostic input identity and canvas cursor belong to the same contact",failures);
					modeSucceeded &= Check(WaitUntil([]
					{
						const auto d=ProductHost().RuntimeSnapshot().eraser;
						return d.active && d.effectiveDiameterDip<=16.1f;
					},3s),"actual pen or touch can become fine with no Move",failures);
					if(flags==kHiddenTestExternalPenFlag)
					{
						development.response=SpeedEraser::ResponseOverride::ScreenPenHybrid;
						ProductHost().SetEraserDevelopmentOptions(development);
						postSource(HiddenTestContactPhase::Move,flags,84,102);
						std::this_thread::sleep_for(60ms);
						modeSucceeded &= Check(ProductHost().RuntimeSnapshot().eraser.response==expected,
							"development selection does not change units inside an active contact",failures);
					}
					postSource(HiddenTestContactPhase::Cancelled,flags,84,102);
					modeSucceeded &= Check(WaitUntil([]{return !ProductHost().RuntimeSnapshot().eraser.active;}),
						"cancel closes true source without mouse lifecycle substitution",failures);
					if(flags==kHiddenTestExternalPenFlag)
					{
						postSource(HiddenTestContactPhase::Down,flags);
						modeSucceeded &= Check(WaitUntil([]
						{
							const auto d=ProductHost().RuntimeSnapshot().eraser;
							return d.active && d.inputType==1 && d.inputSource.kind==SpeedEraser::SourceKind::ExternalPen &&
								d.response==SpeedEraser::ResponseModel::ScreenPenHybrid;
						}),"next independent pen contact applies override without faking Touch",failures);
						postSource(HiddenTestContactPhase::Cancelled,flags);
						modeSucceeded &= Check(WaitUntil([]{return !ProductHost().RuntimeSnapshot().eraser.active;}),
							"forced-response contact completes",failures);
						development.response=SpeedEraser::ResponseOverride::Automatic;
						ProductHost().SetEraserDevelopmentOptions(development);
					}
				}
				ProductHost().SetEraserDevelopmentOptions({});
				// 合成手动大屏通过真实 Host/Down 路径解析；切场景只在下一次接触生效。
				auto classroomState=speedState;classroomState.paintDevice=0;
				PublishProductState(classroomState);
				SpeedEraser::DevelopmentOptions classroomDevelopment;classroomDevelopment.diagnostics=true;
				classroomDevelopment.touchAreaTrace=true; // 复用限频诊断观察运动期间速度，不逐包输出。
				classroomDevelopment.scale=SpeedEraser::ScaleOverride::ManualSurface;
				classroomDevelopment.calibration={1,139,78,0};
				ProductHost().SetEraserDevelopmentOptions(classroomDevelopment);
				modeSucceeded &= Check(WaitUntil([]{return ProductHost().EraserDisplayScaleSnapshot().development.scale==
					SpeedEraser::ScaleOverride::ManualSurface;}),"manual classroom scale reaches Host before new Down",failures);
				postSource(HiddenTestContactPhase::Down,kHiddenTestTouchFlag,60,120);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.active && d.response==SpeedEraser::ResponseModel::DirectTouch &&
						d.motionSource==SpeedEraser::ScaleSource::ManualCalibration &&
						d.requestedDeviceMode==SpeedEraser::DeviceMode::LargeScreen &&
						std::abs(d.sweepEnterSpeed-350)<0.01f && std::abs(d.largeTargetSpeed-1300)<0.01f &&
						std::abs(d.cursorDiameterPx-d.nextRadiusPx*2)<0.01f;}),
					"manual classroom Touch ingress latches scene curve and matching cursor",failures);
				const auto beforeClassroomMoves=ProductHost().RuntimeSnapshot().inputMovePublished;
				constexpr int classroomMoveCount=40;
				constexpr int classroomLastX=60+classroomMoveCount*2;
				for(int i=1;i<=classroomMoveCount;++i)
				{
					postSource(HiddenTestContactPhase::Move,kHiddenTestTouchFlag,60+i*2,120);
					std::this_thread::sleep_for(40ms);
				}
				modeSucceeded &= Check(WaitUntil([beforeClassroomMoves,classroomMoveCount]{const auto s=ProductHost().RuntimeSnapshot();
					const auto& d=s.eraser;
					return s.inputMovePublished>=beforeClassroomMoves+classroomMoveCount && d.active &&
						d.effectiveDiameterDip>=31.5f && d.effectiveDiameterDip<=35.2f && d.targetDiameterDip<=35.2f &&
						std::abs(d.cursorDiameterPx-d.nextRadiusPx*2)<0.01f;}),
					"manual classroom ordinary local Touch remains near the selected B",failures);
				const auto classroomObserved=ProductHost().RuntimeSnapshot().eraser;
				std::fprintf(stderr,"[TouchSceneHidden] unit=%s speed=%.3f sweepSpeed=%.3f targetDIP=%.3f actualDIP=%.3f cursorPx=%.3f geometryPx=%.3f\n",
					SpeedEraser::MotionUnitName(classroomObserved.motionUnit),classroomObserved.speed,classroomObserved.sweepSpeed,
					classroomObserved.targetDiameterDip,classroomObserved.effectiveDiameterDip,
					classroomObserved.cursorDiameterPx,classroomObserved.nextRadiusPx*2);
				PublishProductState(speedState);
				std::this_thread::sleep_for(60ms);
				postSource(HiddenTestContactPhase::Move,kHiddenTestTouchFlag,classroomLastX+2,120);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.active && d.requestedDeviceMode==SpeedEraser::DeviceMode::LargeScreen &&
						std::abs(d.largeTargetSpeed-1300)<0.01f;}),
					"active Touch keeps its latched scene after product setting changes",failures);
				const auto beforeClassroomUp=ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(postSource(HiddenTestContactPhase::Up,kHiddenTestTouchFlag,classroomLastX+2,120),
					"post classroom Touch Up",failures);
				modeSucceeded &= Check(WaitUntil([beforeClassroomUp]{const auto s=ProductHost().RuntimeSnapshot();
					return !s.eraser.active && s.inputTerminalPublished>beforeClassroomUp.inputTerminalPublished &&
						s.inputRecycled>beforeClassroomUp.inputRecycled;}),
					"manual classroom contact closes and retires before scene change",failures);
				postSource(HiddenTestContactPhase::Down,kHiddenTestTouchFlag,60,120);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.active && d.requestedDeviceMode==SpeedEraser::DeviceMode::Laptop &&
						std::abs(d.largeTargetSpeed-512.5f)<0.01f;}),
					"next Touch contact receives explicit Laptop cap with the same manual scale",failures);
				const auto beforeSceneCancel=ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(postSource(HiddenTestContactPhase::Cancelled,kHiddenTestTouchFlag,60,120),
					"post manual scene Touch Cancel",failures);
				modeSucceeded &= Check(WaitUntil([beforeSceneCancel]{const auto s=ProductHost().RuntimeSnapshot();
					return !s.eraser.active && s.inputTerminalPublished>beforeSceneCancel.inputTerminalPublished &&
						s.inputRecycled>beforeSceneCancel.inputRecycled;}),
					"manual scene probe cancels and retires old route before the next Touch",failures);
				ProductHost().SetEraserDevelopmentOptions({});
				// 面积辅助通过真实 mailbox、控制器、光标、模型和保存链路验收。
				const auto areaProbe=[&](const char* label)
				{
					const auto s=ProductHost().RuntimeSnapshot();const auto& d=s.eraser;
					std::fprintf(stderr,"[AreaProbe] %s mode=%u dip=%g cursor=%g floor=%g ref=%g firstRef=%g refDip=%gx%g recoveries=%u recoveryMs=%g recovering=%d releasing=%d aboveB=%d active=%d age=%g reason=%d points=%llu history=%g anchor=%d radius=%g frame=%llu\n",
						label,static_cast<unsigned>(requiredMode),d.effectiveDiameterDip,d.cursorDiameterPx,d.contactArea.activeFloorDip,
						d.contactArea.referenceFloorDip,d.contactArea.firstReferenceFloorDip,
						d.contactArea.referenceWidthDip,d.contactArea.referenceHeightDip,d.contactArea.recoveryCount,
						d.contactArea.recoveryMotionSeconds*1000,d.contactArea.recovering,d.contactArea.releasing,
						d.contactArea.areaFloorAboveStandard,d.contactArea.active,d.idleSeconds,static_cast<int>(d.contactArea.reason),
						static_cast<unsigned long long>(d.realPointCount),d.historyRadiusPx,d.resumedWithAnchor,d.resumedMaxRadiusPx,
						static_cast<unsigned long long>(d.frameSequence));
				};
				const auto setAreaOption=[&](bool enabled)
				{
					auto options=ProductHost().EraserDevelopmentOptions();
					options.touchContactAreaAssistance=enabled;options.diagnostics=true;
					ProductHost().SetEraserDevelopmentOptions(options);
					return WaitUntil([enabled]{return ProductHost().RuntimeSnapshot().touchContactAreaAssistanceEnabled==enabled;});
				};
				modeSucceeded &= Check(setAreaOption(false),"apply independent area option",failures);
				postSource(HiddenTestContactPhase::Hover,kHiddenTestMouseFlag,60,80);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.preview && d.inputType==2 && d.effectiveDiameterDip<=16.01f &&
						d.inputPositionValid && std::abs(d.inputCanvasXpx-60)<0.01f &&
						d.cursorVisible && std::abs(d.cursorCanvasXpx-60)<0.01f;}),
					"prepare frozen mouse fine hover with matching diagnostic position",failures);
				const auto beforeToggle=ProductHost().RuntimeSnapshot().eraser;
				modeSucceeded &= Check(setAreaOption(true),"enable touch-only area assistance",failures);
				std::this_thread::sleep_for(60ms);
				modeSucceeded &= Check(std::abs(ProductHost().RuntimeSnapshot().eraser.effectiveDiameterDip-beforeToggle.effectiveDiameterDip)<0.001f,
					"area toggle does not reset mouse fine hover",failures);
				const SpeedEraser::ContactLengthMetrics syntheticAxis{2,1000,0,30000,true};
				// 公式 E 按逻辑范围比换算：宽高范围取位置轴的 10 倍，原值 300×200 得 30×20 px，与下面 {400,280,40,28} 同为 10:1。
				const SpeedEraser::ContactLengthMetrics syntheticSpan{2,10000,0,300000,true};
				const auto areaTransform=SpeedEraser::ResolveContactLengthTransform(syntheticAxis,syntheticSpan,1,1,1);
				const auto convertedArea=SpeedEraser::ConvertContactArea(300,200,areaTransform,areaTransform);
				modeSucceeded &= Check(convertedArea.units==SpeedEraser::ContactAreaUnits::CanvasPixels &&
					std::abs(convertedArea.widthPx-30)<0.001f && std::abs(convertedArea.heightPx-20)<0.001f,
					"synthetic metadata uses the product relative-length converter before eraser ingress",failures);
				modeSucceeded &= Check(WaitUntil([modeDownBaseline,modeRecycledBaseline]{
					const auto s=ProductHost().RuntimeSnapshot();
					return s.inputDownPublished>=modeDownBaseline &&
						s.inputRecycled>=modeRecycledBaseline &&
						s.inputDownPublished-modeDownBaseline==s.inputRecycled-modeRecycledBaseline;}),
					"all current-run contact routes retire before area Touch Down",failures);
				ProductHost().SetHiddenTestContactArea(convertedArea);
				const auto beforeAreaDown=ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(postSource(HiddenTestContactPhase::Down,kHiddenTestTouchFlag,60,140),
					"post area Touch Down",failures);
				modeSucceeded &= Check(WaitUntil([beforeAreaDown]{const auto s=ProductHost().RuntimeSnapshot();
					const auto& d=s.eraser;
					return s.inputDownPublished>beforeAreaDown.inputDownPublished && d.active &&
						d.inputType==0 && d.contactArea.enabled && d.contactGeneration>0 &&
						d.inputPositionValid && std::abs(d.inputCanvasYpx-140)<0.01f;}),
					"real area Touch Down reaches this contact generation",failures);
				std::this_thread::sleep_for(120ms);
				modeSucceeded &= Check(ProductHost().RuntimeSnapshot().eraser.effectiveDiameterDip<=16.01f,
					"Touch Down with a large reported finger still starts small",failures);
				int areaX=60;
				const auto areaMovesBefore=ProductHost().RuntimeSnapshot().inputMovePublished;
				bool areaMovesPosted=true;
				for(int i=1;i<=35;++i)
				{
					areaX=60+i;areaMovesPosted &= postSource(HiddenTestContactPhase::Move,kHiddenTestTouchFlag,areaX,140);
					std::this_thread::sleep_for(30ms);
				}
				modeSucceeded &= Check(areaMovesPosted,"post all slow area Touch Moves",failures);
				const auto areaIngress=ProductHost().RuntimeSnapshot();
				std::fprintf(stderr,"[AreaIngress] mode=%u movesPublishedSoFar=%llu generation=%llu active=%d areaEnabled=%d sampleValid=%d referenceReady=%d areaActive=%d diameter=%.3f target=%.3f floor=%.3f idleMs=%.1f points=%llu\n",
					static_cast<unsigned>(requiredMode),
					static_cast<unsigned long long>(areaIngress.inputMovePublished-areaMovesBefore),
					static_cast<unsigned long long>(areaIngress.eraser.contactGeneration),
					areaIngress.eraser.active,areaIngress.eraser.contactArea.enabled,
					areaIngress.eraser.contactArea.sampleValid,
					areaIngress.eraser.contactArea.referenceReady,
					areaIngress.eraser.contactArea.active,
					areaIngress.eraser.effectiveDiameterDip,areaIngress.eraser.targetDiameterDip,
					areaIngress.eraser.contactArea.activeFloorDip,areaIngress.eraser.idleSeconds*1000,
					static_cast<unsigned long long>(areaIngress.eraser.realPointCount));
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.active && d.contactArea.active && d.effectiveDiameterDip>38.5f && d.effectiveDiameterDip<40.0f &&
					std::abs(d.cursorDiameterPx-d.nextRadiusPx*2)<0.01f;}),"slow Touch drag has matching area-assisted cursor and geometry",failures);
				const auto assisted=ProductHost().RuntimeSnapshot();
				ProductHost().SetHiddenTestContactArea({400,280,40,28,SpeedEraser::ContactAreaUnits::CanvasPixels});
				for(int i=0;i<6;++i)
				{
					postSource(HiddenTestContactPhase::Move,kHiddenTestTouchFlag,areaX,140);
					std::this_thread::sleep_for(30ms);
				}
				const auto pressed=ProductHost().RuntimeSnapshot();
				areaProbe("before-held-check");
				modeSucceeded &= Check(std::abs(pressed.eraser.contactArea.referenceFloorDip-39)<0.01f &&
					pressed.eraser.cursorDiameterPx<=assisted.eraser.cursorDiameterPx+0.05f,
					"larger same-position area does not create larger erasure",failures);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.active && !d.needsAnimation && d.contactArea.active &&
					std::abs(d.effectiveDiameterDip-d.contactArea.activeFloorDip)<0.001f;}),"held Touch settles at accepted assistance floor",failures);
				// 等真实模型结果排空后再断言休眠；首次达到floor时仍可能有待消费的旧Move。
				modeSucceeded &= Check(WaitUntil([]{
					const auto before=ProductHost().RuntimeSnapshot().eraser;
					if(!before.active || before.needsAnimation || !before.contactArea.active)return false;
					std::this_thread::sleep_for(100ms);
					const auto after=ProductHost().RuntimeSnapshot().eraser;
					return after.active && !after.needsAnimation && after.contactArea.active &&
						after.realPointCount==before.realPointCount &&
						std::abs(after.effectiveDiameterDip-after.contactArea.activeFloorDip)<0.001f;
				},3s),"area floor waits for the previously queued model output",failures);
				areaProbe("after-held-check");
				const auto resting=ProductHost().RuntimeSnapshot();
				std::this_thread::sleep_for(150ms);
				modeSucceeded &= Check(ProductHost().RuntimeSnapshot().eraser.frameSequence<=resting.eraser.frameSequence+2,
					"stable assistance floor sleeps until data expiry",failures);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.active && d.effectiveDiameterDip<=16.01f &&
					 d.contactArea.reason==SpeedEraser::ContactAreaReason::Expired;},5s),
					"no Move: scheduled expiry releases stale assistance",failures);
				const auto expired=ProductHost().RuntimeSnapshot();
				modeSucceeded &= Check(expired.eraser.historyRadiusPx>expired.eraser.nextRadiusPx*1.5f &&
					expired.eraser.realPointCount==resting.eraser.realPointCount,"area expiry preserves historical geometry",failures);
				// 明确覆盖真实长停顿，不只依赖约4秒的面积过期窗口。
				std::this_thread::sleep_for(7s);
				areaProbe("before-resume");
				postSource(HiddenTestContactPhase::Move,kHiddenTestTouchFlag,areaX+4,144);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.resumedWithAnchor && d.resumedMaxRadiusPx<=10 && d.idleModelReanchors>0 && d.evidenceSeconds<0.0001;}),"long-idle Touch resume preserves current radius without synthetic speed",failures);
				areaProbe("after-resume");
				modeSucceeded &= Check(CheckSizeBoundaryFile(ProductHost().RuntimeSnapshot().eraser, eraserRoot.path),
					"area-assisted size boundary survives actual UInk save/read/import",failures);
				ProductHost().SetHiddenTestContactArea({0,0,0,0,SpeedEraser::ContactAreaUnits::CanvasPixels});
				postSource(HiddenTestContactPhase::Up,kHiddenTestTouchFlag,areaX+4,144);
				modeSucceeded &= Check(WaitUntil([]{return !ProductHost().RuntimeSnapshot().eraser.active;}),
					"Touch terminal zero area completes without reopening erasure",failures);
				const auto areaHistory=ProductHost().RuntimeSnapshot();
				PublishProductCommand(Bridge::CommandType::Undo);
				modeSucceeded &= Check(WaitUntil([areaHistory]{return ProductHost().RuntimeSnapshot().undoCommandCount>areaHistory.undoCommandCount;}),
					"area geometry supports real Undo",failures);
				PublishProductCommand(Bridge::CommandType::Redo);
				modeSucceeded &= Check(WaitUntil([areaHistory]{return ProductHost().RuntimeSnapshot().redoCommandCount>areaHistory.redoCommandCount;}),
					"area geometry supports real Redo",failures);
				// 旧参考失配先按原规则回落；只有后续真实拖动可恢复，光标与新几何仍共用同一尺寸。
				ProductHost().SetHiddenTestContactArea({200,400,20,40,SpeedEraser::ContactAreaUnits::CanvasPixels});
				const auto recoveryDownBefore=ProductHost().RuntimeSnapshot().inputDownPublished;
				postSource(HiddenTestContactPhase::Down,kHiddenTestTouchFlag,60,170);
				modeSucceeded &= Check(WaitUntil([recoveryDownBefore]{const auto s=ProductHost().RuntimeSnapshot();
					return s.inputDownPublished>recoveryDownBefore && s.eraser.active && s.eraser.contactArea.enabled;}),
					"recovery probe starts a fresh Touch area contact",failures);
				int recoveryX=60;
				for(int i=1;i<=35;++i)
				{
					recoveryX=60+i;postSource(HiddenTestContactPhase::Move,kHiddenTestTouchFlag,recoveryX,170);
					std::this_thread::sleep_for(30ms);
				}
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.active && d.contactArea.referenceReady &&
						std::abs(d.contactArea.firstReferenceFloorDip-50)<0.01f && d.effectiveDiameterDip>45;}),
					"recovery probe first establishes its bounded narrow reference",failures);
				ProductHost().SetHiddenTestContactArea({520,500,52,50,SpeedEraser::ContactAreaUnits::CanvasPixels});
				for(int i=0;i<30;++i)
				{
					postSource(HiddenTestContactPhase::Move,kHiddenTestTouchFlag,recoveryX,170);
					std::this_thread::sleep_for(30ms);
				}
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.active && d.contactArea.referenceReady && d.contactArea.recoveryCount==0 &&
						!d.contactArea.areaFloorAboveStandard && d.effectiveDiameterDip<=32.5f;},3s),
					"stationary relative outlier releases the old floor without recovering",failures);
				areaProbe("recovery-released");
				const auto releasedArea=ProductHost().RuntimeSnapshot().eraser;
				for(int i=1;i<=35;++i)
				{
					recoveryX=95+i;postSource(HiddenTestContactPhase::Move,kHiddenTestTouchFlag,recoveryX,170);
					std::this_thread::sleep_for(30ms);
				}
				modeSucceeded &= Check(WaitUntil([releasedArea]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.active && d.contactArea.recoveryCount==1 && d.contactArea.referenceWidthDip>50 &&
						d.contactArea.referenceFloorDip<=d.contactArea.firstReferenceFloorDip+0.01f &&
						d.effectiveDiameterDip>40 && d.realPointCount>releasedArea.realPointCount &&
						std::abs(d.cursorDiameterPx-d.nextRadiusPx*2)<0.01f &&
						std::abs(d.historyRadiusPx-d.nextRadiusPx)<0.01f;},3s),
					"real drag restores capped area reference with matching cursor and new geometry",failures);
				areaProbe("recovery-restored");
				postSource(HiddenTestContactPhase::Up,kHiddenTestTouchFlag,recoveryX,170);
				modeSucceeded &= Check(WaitUntil([]{return !ProductHost().RuntimeSnapshot().eraser.active;}),
					"recovered Touch contact closes without leaking area state",failures);
				ProductHost().SetHiddenTestContactArea({300,200,30,20,SpeedEraser::ContactAreaUnits::CanvasPixels});
				modeSucceeded &= Check(setAreaOption(false),"disable area independently of Touch speed",failures);
				postSource(HiddenTestContactPhase::Down,kHiddenTestTouchFlag,60,170);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.active && !d.contactArea.enabled && d.effectiveDiameterDip<=16.01f;}),"next Touch contact uses disabled option and small start",failures);
				std::this_thread::sleep_for(7s);
				postSource(HiddenTestContactPhase::Up,kHiddenTestTouchFlag,60,170);
				modeSucceeded &= Check(WaitUntil([]{return !ProductHost().RuntimeSnapshot().eraser.active;}),"long held Touch Up ends without a model gap failure",failures);
				modeSucceeded &= Check(setAreaOption(true),"restore experimental setting for fixed bypass test",failures);
				auto fixedState=speedState;fixedState.tool=Bridge::Tool::FixedEraser;PublishProductState(fixedState);
				const auto fixedBefore=ProductHost().RuntimeSnapshot().inputDownPublished;
				postSource(HiddenTestContactPhase::Down,kHiddenTestTouchFlag,60,170);
				modeSucceeded &= Check(WaitUntil([fixedBefore]{const auto s=ProductHost().RuntimeSnapshot();
					const auto& d=s.eraser;
					return s.inputDownPublished>fixedBefore && std::abs(d.cursorDiameterPx-32)<0.01f &&
						d.eraserKind==SpeedEraser::EraserKind::Fixed && d.inputPositionValid &&
						std::abs(d.inputCanvasXpx-60)<0.01f && std::abs(d.inputCanvasYpx-170)<0.01f &&
						std::abs(d.targetDiameterDip-d.effectiveDiameterDip)<0.01f;}),
					"fixed Touch eraser ignores area and uses default32 DIP",failures);
				postSource(HiddenTestContactPhase::Cancelled,kHiddenTestTouchFlag,60,170);
				ProductHost().SetHiddenTestContactArea({});

				// 五入口读取同一配置快照，但逐contact解析，不沿用首指的Fixed/Speed结果。
				auto entryState=speedState;entryState.tool=Bridge::Tool::ConfiguredEraser;
				const std::array<WPARAM,5> entryFlags={kHiddenTestMouseFlag,kHiddenTestRightMouseFlag,kHiddenTestTouchFlag,
					kHiddenTestIntegratedPenFlag,kHiddenTestIntegratedPenFlag|kHiddenTestPenTailFlag};
				SpeedEraser::DevelopmentOptions entryDevelopment;entryDevelopment.diagnostics=true;entryDevelopment.touchAreaTrace=true;
				ProductHost().SetEraserDevelopmentOptions(entryDevelopment);
				for(size_t entry=0;entry<entryFlags.size();++entry)
				for(const auto kind:{SpeedEraser::EraserKind::Fixed,SpeedEraser::EraserKind::Speed})
				{
					entryState.eraserInputs.entries[entry].kind=kind;
					PublishProductState(entryState);std::this_thread::sleep_for(40ms);
					const double before=ProductHost().RuntimeSnapshot().eraser.downSeconds;
					postSource(HiddenTestContactPhase::Down,entryFlags[entry],50+static_cast<int>(entry)*30,180);
					modeSucceeded &= Check(WaitUntil([entry,kind,before]
					{
						const auto d=ProductHost().RuntimeSnapshot().eraser;
						return d.eraserContact && d.downSeconds>before && d.entry==static_cast<SpeedEraser::InputEntry>(entry) &&
							d.eraserKind==kind && std::abs(d.downDiameterPx-d.firstPointRadiusPx*2)<0.01f &&
							(kind!=SpeedEraser::EraserKind::Fixed || std::abs(d.cursorDiameterPx-32)<0.01f);
					}),"five configured eraser inputs agree with first-point geometry",failures);
					postSource(HiddenTestContactPhase::Cancelled,entryFlags[entry],50+static_cast<int>(entry)*30,180);
					modeSucceeded &= Check(WaitUntil([]{return !ProductHost().RuntimeSnapshot().eraser.eraserContact;}),
						"configured eraser input retires independently",failures);
				}
				// 全局尺寸变化经真实Host发布：固定光标、Down和首点共享B，活动接触保持旧B。
				for (auto base : {SpeedEraser::BaseSize::Small, SpeedEraser::BaseSize::Medium, SpeedEraser::BaseSize::Large})
				{
					entryState.eraserInputs.baseSize=base;
					SpeedEraser::SetGlobalAutomatic(entryState.eraserInputs,false);
					PublishProductState(entryState);std::this_thread::sleep_for(40ms);
					for(size_t entry=0;entry<entryFlags.size();++entry)
					{
						const double before=ProductHost().RuntimeSnapshot().eraser.downSeconds;
						postSource(HiddenTestContactPhase::Down,entryFlags[entry],130,160);
						modeSucceeded &= Check(WaitUntil([before,base]{const auto d=ProductHost().RuntimeSnapshot().eraser;
							return d.eraserContact && d.downSeconds>before && std::abs(d.downDiameterPx-static_cast<int>(base))<0.01f &&
								std::abs(d.downDiameterPx-d.firstPointRadiusPx*2)<0.01f;}),"globalB reaches five fixed entry first points",failures);
						postSource(HiddenTestContactPhase::Cancelled,entryFlags[entry],130,160);
						modeSucceeded &= Check(WaitUntil([]{return !ProductHost().RuntimeSnapshot().eraser.eraserContact;}),"globalB contact retires",failures);
					}
				}
				entryState.eraserInputs.baseSize=SpeedEraser::BaseSize::Small;
				PublishProductState(entryState);std::this_thread::sleep_for(40ms);
				postSource(HiddenTestContactPhase::Down,entryFlags[0],100,160);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.eraserContact && std::abs(d.downDiameterPx-static_cast<int>(SpeedEraser::BaseSize::Small))<0.01f;}),"small active contact starts",failures);
				entryState.eraserInputs.baseSize=SpeedEraser::BaseSize::Large;
				PublishProductState(entryState);std::this_thread::sleep_for(60ms);
				postSource(HiddenTestContactPhase::Move,entryFlags[0],110,160);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.eraserContact && std::abs(d.cursorDiameterPx-static_cast<int>(SpeedEraser::BaseSize::Small))<0.01f;}),"active contact latches oldB across global change",failures);
				postSource(HiddenTestContactPhase::Cancelled,entryFlags[0],110,160);
				modeSucceeded &= Check(WaitUntil([]{return !ProductHost().RuntimeSnapshot().eraser.eraserContact;}),"latched contact ends",failures);
				entryState.eraserInputs=speedState.eraserInputs;
				// 笔尖/左键绘画仍是绘画；右键和笔尾是临时覆盖，不污染selectedTool。
				entryState.tool=Bridge::Tool::Pen;PublishProductState(entryState);std::this_thread::sleep_for(40ms);
				for(size_t entry:{size_t{0},size_t{3},size_t{1},size_t{4}})
				{
					const double before=ProductHost().RuntimeSnapshot().eraser.downSeconds;
					postSource(HiddenTestContactPhase::Down,entryFlags[entry],100,190);
					modeSucceeded &= Check(WaitUntil([before,entry]
					{
						const auto d=ProductHost().RuntimeSnapshot().eraser;
						return d.downSeconds>before && (entry==1 || entry==4?
							d.eraserContact && d.selectedTool!=d.effectiveTool:
							!d.eraserContact && d.selectedTool==d.effectiveTool);
					}),"right/tail override only erasing and leave ordinary drawing unchanged",failures);
					postSource(HiddenTestContactPhase::Cancelled,entryFlags[entry],100,190);
					std::this_thread::sleep_for(50ms);
				}
				entryState.tool=Bridge::Tool::ConfiguredEraser;
				entryState.eraserInputs.entries[0].kind=SpeedEraser::EraserKind::Fixed;
				entryState.eraserInputs.entries[1].kind=SpeedEraser::EraserKind::Speed;
				PublishProductState(entryState);std::this_thread::sleep_for(40ms);
				postSource(HiddenTestContactPhase::Down,entryFlags[0],40,180);
				std::this_thread::sleep_for(40ms);
				postSource(HiddenTestContactPhase::Down,entryFlags[1],260,180);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.eraserContact && d.entry==SpeedEraser::InputEntry::MouseRight && d.eraserKind==SpeedEraser::EraserKind::Speed;}),
					"same batch left Fixed and right Speed remain independent",failures);
				postSource(HiddenTestContactPhase::Cancelled,entryFlags[1],260,180);
				std::this_thread::sleep_for(40ms);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.eraserContact && d.entry==SpeedEraser::InputEntry::MouseLeft && d.eraserKind==SpeedEraser::EraserKind::Fixed;}),
					"retiring right does not replace left entry configuration",failures);
				postSource(HiddenTestContactPhase::Cancelled,entryFlags[0],40,180);
				modeSucceeded &= Check(WaitUntil([]{return !ProductHost().RuntimeSnapshot().eraser.eraserContact;}),
					"same-batch mouse contacts retire",failures);
				postSource(HiddenTestContactPhase::Hover,entryFlags[1],260,180);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.preview && d.entry==SpeedEraser::InputEntry::MouseRight &&
						d.inputType==3;}),
					"right mouse preview reports the right input type",failures);
				for(auto& setting:entryState.eraserInputs.entries)setting.kind=SpeedEraser::EraserKind::Speed;
				PublishProductState(entryState);std::this_thread::sleep_for(40ms);
				// 真实绘制链路复现无害诊断revision后的屏幕笔落笔，首点不能从16跳32/50。
				postSource(HiddenTestContactPhase::Hover,entryFlags[3],80,180);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.preview && d.entry==SpeedEraser::InputEntry::PenTip && d.effectiveDiameterDip<=16.1f;},3s),
					"integrated pen establishes fine Hover",failures);
				entryDevelopment.diagnostics=false;ProductHost().SetEraserDevelopmentOptions(entryDevelopment);
				std::this_thread::sleep_for(40ms);
				postSource(HiddenTestContactPhase::Down,entryFlags[3],80,180);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.active && d.entry==SpeedEraser::InputEntry::PenTip && d.sessionInherited &&
						d.downDiameterPx<=16.5f && std::abs(d.downDiameterPx-d.firstPointRadiusPx*2)<0.01f;}),
					"pen metadata-only revision preserves fine Down and actual first point",failures);
				postSource(HiddenTestContactPhase::Cancelled,entryFlags[3],80,180);
				std::this_thread::sleep_for(50ms);
				for(size_t entry:{size_t{0},size_t{1},size_t{3},size_t{4}})
				{
					postSource(HiddenTestContactPhase::Down,entryFlags[entry],40,180);
					std::this_thread::sleep_for(40ms);
					for(int n=0;n<65;++n)
					{
						postSource(HiddenTestContactPhase::Move,entryFlags[entry],n%2?40:270,180);
						std::this_thread::sleep_for(16ms);
					}
					int gapX=270,gapY=180;
					for(int gapMs:{20,50,100,200,500,2000})
					{
						const auto before=ProductHost().RuntimeSnapshot().eraser;
						postSource(HiddenTestContactPhase::Up,entryFlags[entry],gapX,gapY);
						std::this_thread::sleep_for(std::chrono::milliseconds(gapMs));
						// 远离旧落点，尺寸连续绝不作为断触连接证据。
						gapX=gapX==40?270:40;gapY=gapY==40?180:40;
						postSource(HiddenTestContactPhase::Down,entryFlags[entry],gapX,gapY);
						modeSucceeded &= Check(WaitUntil([before,entry]
						{
							const auto d=ProductHost().RuntimeSnapshot().eraser;
							return d.active && d.entry==static_cast<SpeedEraser::InputEntry>(entry) && d.downSeconds>before.downSeconds &&
								d.sessionInherited && std::abs(d.downDiameterPx-d.firstPointRadiusPx*2)<0.01f;
						}),"non-Touch independent Down inherits event-time size and matching first radius",failures);
						const auto after=ProductHost().RuntimeSnapshot().eraser;
						std::fprintf(stderr,"[EntryIngress] mode=%u entry=%zu gapMs=%d beforePx=%g downPx=%g firstRadius=%g cursorPx=%g points=%llu reason=%s\n",
							static_cast<unsigned>(requiredMode),entry,gapMs,before.cursorDiameterPx,after.downDiameterPx,
							after.firstPointRadiusPx,after.cursorDiameterPx,static_cast<unsigned long long>(after.realPointCount),after.sessionReason);
						modeSucceeded &= Check(after.realPointCount<=2,"independent Down starts a new geometry list, without a gap capsule",failures);
					}
					postSource(HiddenTestContactPhase::Cancelled,entryFlags[entry],gapX,gapY);
					std::this_thread::sleep_for(50ms);
				}
				auto inkState=speedState;inkState.tool=Bridge::Tool::HardPen;
				PublishProductState(inkState);std::this_thread::sleep_for(50ms);
				postSource(HiddenTestContactPhase::Down,kHiddenTestIntegratedPenFlag,110,100);
				modeSucceeded &= Check(WaitUntil([]{const auto d=ProductHost().RuntimeSnapshot().eraser;
					return d.inputContact && !d.eraserContact && d.inputType==1 && d.inputPositionValid &&
						std::abs(d.inputCanvasXpx-110)<0.01f && std::abs(d.inputCanvasYpx-100)<0.01f;}),
					"ordinary pen contact reports its input position without an eraser size",failures);
				postSource(HiddenTestContactPhase::Cancelled,kHiddenTestIntegratedPenFlag,110,100);
				modeSucceeded &= Check(WaitUntil([]{return !ProductHost().RuntimeSnapshot().eraser.inputContact;}),
					"ordinary pen diagnostic contact closes",failures);

				ProductHost().SetEraserDevelopmentOptions({});


			}

			if (exerciseCommands)
				modeSucceeded &= CheckPresentationPersistence(service, drawpad, presentation, callbacks, options, presentationRoot, failures);

			const auto stopStarted = std::chrono::steady_clock::now();
			StopProduct();
			const auto stopElapsed = std::chrono::steady_clock::now() - stopStarted;
			if (exerciseCommands)
				modeSucceeded &= CheckPresentationRequestBalance(failures);
			modeSucceeded &= Check(stopElapsed < 10s && !ProductRunning() &&
				!ProductFirstFrameReady(), "bounded complete Draw3 stop", failures);
			modeSucceeded &= Check(IsWindow(drawpad) && IsWindow(presentation) &&
				!IsWindowVisible(drawpad) && !IsWindowVisible(presentation) &&
				GetWindow(drawpad, GW_OWNER) == presentation &&
				GetWindow(presentation, GW_OWNER) == freeze,
				"Host stop leaves hidden Window Service HWND intact", failures);
			const bool removedCommands = commandRoot.Remove();
			const bool removedPresentation = presentationRoot.Remove();
			modeSucceeded &= Check(removedCommands && removedPresentation,
				"remove isolated hidden PPT persistence roots", failures);
			modeSucceeded &= Check(eraserRoot.Remove(), "remove isolated eraser round-trip root", failures);
			return modeSucceeded;
		}
	}

	// 独立前缀不计入 105 个 GPU 用例；使用正式选择函数检查推广边界和精确诊断覆盖。
	static bool CheckShaderSelectionPolicy() noexcept
	{
		struct PolicyCase
		{
			const char* name;
			int major, minor;
			D3D_DRIVER_TYPE driver;
			bool diagnostics;
			std::wstring_view guardedOverride;
			bool expected;
		};
		constexpr PolicyCase cases[] = {
			{ "win7.warp.auto", 6, 1, D3D_DRIVER_TYPE_WARP, false, L"", true },
			{ "win7.hardware.auto", 6, 1, D3D_DRIVER_TYPE_HARDWARE, false, L"", false },
			{ "win7.unknown.auto", 6, 1, D3D_DRIVER_TYPE_UNKNOWN, false, L"", false },
			{ "win7.reference.auto", 6, 1, D3D_DRIVER_TYPE_REFERENCE, false, L"", false },
			{ "win11.warp.auto", 10, 0, D3D_DRIVER_TYPE_WARP, false, L"", false },
			{ "win8.warp.auto", 6, 2, D3D_DRIVER_TYPE_WARP, false, L"", false },
			{ "vista.warp.auto", 6, 0, D3D_DRIVER_TYPE_WARP, false, L"", false },
			{ "unknown.version", 0, 0, D3D_DRIVER_TYPE_WARP, false, L"", false },
			{ "win7.warp.ignore0", 6, 1, D3D_DRIVER_TYPE_WARP, false, L"0", true },
			{ "win7.hardware.ignore1", 6, 1, D3D_DRIVER_TYPE_HARDWARE, false, L"1", false },
			{ "win11.warp.ignore1", 10, 0, D3D_DRIVER_TYPE_WARP, false, L"1", false },
			{ "win7.warp.diagnostic.auto", 6, 1, D3D_DRIVER_TYPE_WARP, true, L"", true },
			{ "win7.warp.diagnostic.original", 6, 1, D3D_DRIVER_TYPE_WARP, true, L"0", false },
			{ "win7.warp.diagnostic.guarded", 6, 1, D3D_DRIVER_TYPE_WARP, true, L"1", true },
			{ "win7.hardware.diagnostic.auto", 6, 1, D3D_DRIVER_TYPE_HARDWARE, true, L"", false },
			{ "win7.hardware.diagnostic.original", 6, 1, D3D_DRIVER_TYPE_HARDWARE, true, L"0", false },
			{ "win7.hardware.diagnostic.guarded", 6, 1, D3D_DRIVER_TYPE_HARDWARE, true, L"1", true },
			{ "win11.warp.diagnostic.guarded", 10, 0, D3D_DRIVER_TYPE_WARP, true, L"1", true },
			{ "win11.warp.diagnostic.original", 10, 0, D3D_DRIVER_TYPE_WARP, true, L"0", false },
			{ "win7.warp.invalid01", 6, 1, D3D_DRIVER_TYPE_WARP, true, L"01", true },
			{ "win11.warp.invalid01", 10, 0, D3D_DRIVER_TYPE_WARP, true, L"01", false },
			{ "win7.warp.invalidWord", 6, 1, D3D_DRIVER_TYPE_WARP, true, L"true", true },
			{ "win11.warp.invalidWord", 10, 0, D3D_DRIVER_TYPE_WARP, true, L"true", false },
			{ "win7.warp.invalidSpace", 6, 1, D3D_DRIVER_TYPE_WARP, true, L"1 ", true },
			{ "win11.warp.invalidSpace", 10, 0, D3D_DRIVER_TYPE_WARP, true, L"1 ", false },
			{ "win7.warp.invalid00", 6, 1, D3D_DRIVER_TYPE_WARP, true, L"00", true },
			{ "win11.warp.invalid00", 10, 0, D3D_DRIVER_TYPE_WARP, true, L"00", false }
		};
		unsigned failures = 0;
		for (const auto& item : cases)
		{
			const bool actual = shader_compatibility::UseGuardedPixelShader(
				item.major, item.minor, item.driver, item.diagnostics, item.guardedOverride);
			const bool passed = actual == item.expected;
			if (!passed) ++failures;
			std::fprintf(stderr, "[Draw3ShaderPolicyTest] case=%s expected=%s actual=%s result=%s\n",
				item.name, item.expected ? "guarded" : "original", actual ? "guarded" : "original",
				passed ? "PASS" : "FAIL");
		}
		std::fprintf(stderr, "[Draw3ShaderPolicyTest] cases=%zu failures=%u\n", std::size(cases), failures);
		return failures == 0;
	}

	int RunAuxiliaryPresentationResourceLifecycleTest() noexcept
	{
		int failures = 0;
		try
		{
			Inkeys::Window::Service service(64);
			StyleContext style{ &service };
			struct StopBeforeWindows
			{
				Inkeys::Window::Service& service;
				~StopBeforeWindows() { StopProduct(); service.StopAndJoin(); }
			} stop{ service }; // 声明在 style 后：早退也先真 Stop，再销毁回调上下文和 HWND。
			constexpr int size = 64;
			const auto suffix = std::to_wstring(GetCurrentProcessId());
			std::vector<Inkeys::Window::WindowSpec> specs;
			for (const auto role : { Inkeys::Window::WindowRole::MagnifierHost,
				Inkeys::Window::WindowRole::Freeze,
				Inkeys::Window::WindowRole::DrawpadPresentation,
				Inkeys::Window::WindowRole::Drawpad })
				// Drawpad 须与产品一样经 DrawpadMsgCallback 转发：Host 的触控板/鼠标 owner 启停握手靠它确认，
				// 用 DefWindowProcW 会让启动时的触控板 Stop 等待超时并以 0xE143001D 自终止。
				specs.push_back(MakeHiddenSpec(role, L"Inkeys.AuxReadback." + suffix + L"." +
					std::to_wstring(static_cast<unsigned>(role)),
					role == Inkeys::Window::WindowRole::Drawpad ? HiddenDrawpadWindowProc : DefWindowProcW, size, size));
			if (!Check(service.Start(specs), "auxiliary lifecycle starts hidden owner HWNDs", failures)) return 1;
			const HWND drawpad = service.Handle(Inkeys::Window::WindowRole::Drawpad);
			const HWND auxiliary = service.Handle(Inkeys::Window::WindowRole::DrawpadPresentation);
			{
				GraphicsDeviceResources graphics;
				if (!Check(InitializeGraphicsDevice(graphics, false),
					"auxiliary lifecycle creates real WARP device", failures)) return 1;
				InkRenderer renderer;
				TransparentPresentationController presentation;
				struct ReleaseFixture
				{
					GraphicsDeviceResources& graphics;
					InkRenderer& renderer;
					TransparentPresentationController& presentation;
					~ReleaseFixture()
					{
						graphics.context->ClearState();
						presentation.Shutdown();
						renderer.ReleaseResources();
					}
				} release{ graphics, renderer, presentation };
				TransparentPresentationOptions options;
				options.requireMode = true;
				options.requiredMode = TransparentPresentMode::UlwDirtyRect;
				options.allowDirectComposition = false;
				options.enableHardwareAcceleration = false;
				options.initializeAuxiliaryForUlw = true; // 产品 ULW 不用辅助窗；这里只借 ULW 环境验证辅助读回生命周期。
				if (!Check(presentation.Initialize(drawpad, auxiliary, graphics, renderer, size, size,
					{ &style, &ApplyDrawpadStyle }, options),
					"auxiliary lifecycle initializes production presenter", failures)) return 1;
				Check(presentation.AuxiliaryReadbackPayloadBytes() == 0 &&
					!presentation.AuxiliaryReadbackNeedsFullPresent(),
					"Primary starts without auxiliary pixels and keeps partial-render eligibility", failures);
				const RECT smallDirty{ 0, 0, 1, 1 };
				const auto selected = presentation.SetOutputTarget(TransparentOutputTarget::SelectionUlw);
				Check(presentation.AuxiliaryReadbackNeedsFullPresent(),
					"first auxiliary visual needs complete source composition", failures);
				renderer.ClearRTV(renderer.backBufferRTV.Get(), { 0, 0, 0, 0 });
				if (!Check(presentation.Present(smallDirty, false, 7),
					"real auxiliary transparent initial submission", failures)) return 1;
				const auto clean = presentation.LastPresentObservation();
				const auto payload = presentation.AuxiliaryReadbackPayloadBytes();
				Check(clean.fullFrameAllZeroAlpha && !clean.usedDirtyRect &&
					clean.outputRevision == selected && payload == 2ull * size * size * 4,
					"lazy readback makes an actual full clean frame and owns both pixel stores", failures);
				Check(!presentation.ReleaseAuxiliaryReadbackResources(
					TransparentOutputTarget::SelectionUlw, selected + 1, 7) &&
					presentation.AuxiliaryReadbackPayloadBytes() == payload,
					"stale output acknowledgement cannot retire current pixels", failures);
				if (!Check(service.SetDrawpadSurfaceVisibility(Inkeys::Window::DrawpadSurfaceVisibility::Hidden) &&
					presentation.ReleaseAuxiliaryReadbackResources(TransparentOutputTarget::SelectionUlw, selected, 7),
					"matching native hidden acknowledgement retires readback", failures)) return 1;
				const auto retired = presentation.LastPresentObservation();
				Check(presentation.AuxiliaryReadbackPayloadBytes() == 0 &&
					retired.fullFrameAllZeroAlpha && retired.outputRevision == clean.outputRevision &&
					retired.presentedContentRevision == clean.presentedContentRevision,
					"retirement preserves the real clean/version proof without synthesizing Present", failures);
				presentation.SetOutputTarget(TransparentOutputTarget::PrimaryDrawpad);
				Check(!presentation.AuxiliaryReadbackNeedsFullPresent() &&
					presentation.Resize(size, size) && presentation.AuxiliaryReadbackPayloadBytes() == 0,
					"Primary resize does not resurrect auxiliary readback or force full rendering", failures);

				const auto reentered = presentation.SetOutputTarget(TransparentOutputTarget::SelectionUlw);
				renderer.ClearRTV(renderer.backBufferRTV.Get(), { 0, 0, 0, 0 });
				Microsoft::WRL::ComPtr<ID3D11Texture2D> marker;
				D3D11_TEXTURE2D_DESC description{};
				description.Width = description.Height = description.MipLevels = description.ArraySize = 1;
				description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				description.SampleDesc.Count = 1;
				const std::uint32_t markerPixel = 0xFF804020u;
				const D3D11_SUBRESOURCE_DATA markerData{ &markerPixel, 4, 0 };
				if (!Check(SUCCEEDED(graphics.device->CreateTexture2D(&description, &markerData,
					marker.GetAddressOf())), "create distant real GPU marker", failures)) return 1;
				graphics.context->CopySubresourceRegion(renderer.backBufferTexture.Get(), 0,
					48, 48, 0, marker.Get(), 0, nullptr);
				if (!Check(presentation.Present(smallDirty, false, 8),
					"reentry submits a real coloured auxiliary frame", failures)) return 1;
				Check(!presentation.LastPresentObservation().usedDirtyRect &&
					!presentation.LastPresentObservation().updatedRegionAllZeroAlpha,
					"new readback scans distant pixels outside caller's partial dirty region", failures);
				Check(!presentation.ReleaseAuxiliaryReadbackResources(
					TransparentOutputTarget::SelectionUlw, reentered, 8),
					"nonblank auxiliary output cannot use the empty-selection retirement gate", failures);
				const RECT resizedBounds{ -32000, -32000, -32000 + size + 16, -32000 + size + 16 };
				if (!Check(service.SetBounds(Inkeys::Window::WindowRole::Drawpad, resizedBounds) &&
					renderer.Resize(presentation.SwapChain(), size + 16, size + 16) &&
					presentation.Resize(size + 16, size + 16) && presentation.AuxiliaryReadbackPayloadBytes() == 0 &&
					presentation.AuxiliaryReadbackNeedsFullPresent(),
					"real resize invalidates storage and requires next auxiliary visual to be full", failures)) return 1;
				renderer.ClearRTV(renderer.backBufferRTV.Get(), { 0, 0, 0, 0 });
				if (!Check(presentation.Present(smallDirty, false, 9) &&
					presentation.LastPresentObservation().fullFrameAllZeroAlpha,
					"resized auxiliary establishes another real clean frame", failures)) return 1;
				auto savedBackBuffer = renderer.backBufferTexture;
				renderer.backBufferTexture.Reset();
				Check(!presentation.Present(smallDirty, true, 10) && presentation.RecoveryPending() &&
					!presentation.LastPresentObservation().fullFrameAllZeroAlpha &&
					!presentation.ReleaseAuxiliaryReadbackResources(TransparentOutputTarget::SelectionUlw, reentered, 10),
					"real missing-resource failure cannot create clean/retirement proof", failures);
				renderer.backBufferTexture = savedBackBuffer;
				savedBackBuffer.Reset(); // 测试备份也不能跨恢复持有旧交换链 buffer。
				Check(presentation.RecoverFromRuntimeFailure() && presentation.AuxiliaryReadbackPayloadBytes() == 0,
					"presenter recovery stays lazy for auxiliary pixels", failures);
			}

			// 下半段经过真实 Host：产品 ULW 由穿透的主 Drawpad 承担桌面选择态（2026-11-20），
			// 选择态往返不切辅助目标、不分配辅助像素、不推进输出 revision（不强制整帧）。
			Bridge::ProductState state;
			state.workspace = Bridge::Workspace::Desktop;
			state.selectionMode = true;
			PublishProductState(state);
			HostStartOptions options{ HostPresentationMode::UlwDirtyRect };
			options.allowDirectComposition = false;
			options.enableHardwareAcceleration = false;
			const HostStyleCallbacks callbacks{ &style, &ApplyDrawpadStyle };
			if (!Check(StartProduct(drawpad, auxiliary, callbacks, options),
				"start real ULW single-window Host", failures)) return 1;
			const auto waitForPrimary = [](bool selection)
			{
				return WaitUntil([selection]
				{
					const auto snapshot = ProductHost().RuntimeSnapshot();
					return snapshot.firstFrameReady && snapshot.lastPresentSucceeded &&
						snapshot.selectionMode == selection &&
						snapshot.presentationMode == HostPresentationMode::UlwDirtyRect &&
						snapshot.requestedOutputTarget == HostOutputTarget::PrimaryDrawpad &&
						snapshot.readyOutputTarget == HostOutputTarget::PrimaryDrawpad &&
						snapshot.requestedOutputRevision == snapshot.readyOutputRevision &&
						snapshot.contentRevision == snapshot.presentedContentRevision;
				});
			};
			if (!Check(waitForPrimary(true), "ULW selection starts on the primary Drawpad target", failures)) return 1;
			const auto selectionReady = ProductHost().RuntimeSnapshot();
			Check(selectionReady.auxiliaryReadbackPayloadBytes == 0,
				"ULW selection allocates no auxiliary pixels", failures);
			Check(!IsWindowVisible(auxiliary), "ULW keeps the auxiliary HWND hidden", failures);
			state.selectionMode = false;
			PublishProductState(state);
			if (!Check(waitForPrimary(false), "ULW drawing mode stays on the primary target", failures)) return 1;
			state.selectionMode = true;
			PublishProductState(state);
			if (!Check(waitForPrimary(true), "ULW selection reentry stays on the primary target", failures)) return 1;
			const auto reentered = ProductHost().RuntimeSnapshot();
			Check(reentered.requestedOutputRevision == selectionReady.requestedOutputRevision &&
				reentered.auxiliaryReadbackPayloadBytes == 0,
				"ULW selection round trip neither re-targets nor allocates auxiliary pixels", failures);
			StopProduct();
			Check(ProductHost().RuntimeSnapshot().auxiliaryReadbackPayloadBytes == 0,
				"Host shutdown reports no remaining auxiliary pixels", failures);
		}
		catch (const std::exception& error)
		{
			Report("FAIL", error.what());
			return 1;
		}
		if (failures == 0) Report("PASS", "auxiliary readback lazy allocation, retirement and ULW single-window selection");
		return failures == 0 ? 0 : 1;
	}

	static int RunRendererPixelTestForDriver(D3D_DRIVER_TYPE driver) noexcept
	{
		using Microsoft::WRL::ComPtr;
		constexpr UINT size = 128;
		int failures = 0;
		unsigned productionCases = 0;
		unsigned diagnosticCases = 0, diagnosticFailures = 0;
		unsigned sequenceCases = 0, sequenceFailures = 0;
		unsigned matrixCases = 0, matrixFailures = 0;
		unsigned guardedCases = 0, guardedFailures = 0, referenceUnavailable = 0;
		const char* driverName = driver == D3D_DRIVER_TYPE_HARDWARE ? "hardware" : "warp";
		std::fprintf(stderr, "[Draw3PixelTest] probe_schema=guarded-20261008 driver=%s expected_cases=106 matrix_expected=69 guarded_expected=18\n",
			driver == D3D_DRIVER_TYPE_HARDWARE ? "Hardware" : "WARP");
		std::fprintf(stderr, "[Draw3PixelTest] driver=%s requested=%s\n", driverName, driverName);
		const auto logResult = [&](const char* stage, HRESULT result)
		{
			std::fprintf(stderr, "[Draw3PixelTest] stage=%s hr=0x%08X\n",
				stage, static_cast<unsigned int>(result));
			return SUCCEEDED(result);
		};
		try
		{
			if (!CheckShaderSelectionPolicy()) return 1;
			// 自动修复启用后，仍明确强制原版基线；两项父环境在所有返回/异常路径恢复。
			struct ShaderEnvironmentRestore
			{
				const wchar_t* name;
				std::wstring value;
				bool present = false;
				explicit ShaderEnvironmentRestore(const wchar_t* inputName) : name(inputName)
				{
					SetLastError(ERROR_SUCCESS);
					const DWORD count = GetEnvironmentVariableW(name, nullptr, 0);
					// 空字符串与未定义变量分别保存，不能把存在但为空的父值删掉。
					present = count != 0 || GetLastError() == ERROR_SUCCESS;
					if (count)
					{
						value.resize(count);
						SetLastError(ERROR_SUCCESS);
						const DWORD copied = GetEnvironmentVariableW(name, value.data(), count);
						present = copied < count && (copied != 0 || GetLastError() == ERROR_SUCCESS);
						value.resize(present ? copied : 0);
					}
				}
				~ShaderEnvironmentRestore()
				{
					SetEnvironmentVariableW(name, present ? value.c_str() : nullptr);
				}
			} diagnosticsEnvironmentRestore{ L"INKEYS_DRAW3_WIN7_DIAGNOSTICS" },
				guardedEnvironmentRestore{ L"INKEYS_DRAW3_WIN7_GUARDED_SHADER" };
			if (!SetEnvironmentVariableW(L"INKEYS_DRAW3_WIN7_DIAGNOSTICS", L"1") ||
				!SetEnvironmentVariableW(L"INKEYS_DRAW3_WIN7_GUARDED_SHADER", L"0"))
			{
				logResult("SetOriginalProbeEnvironment", HRESULT_FROM_WIN32(GetLastError()));
				return 1;
			}
			// 测试入口不读取产品配置；显式打开既有 Draw3 诊断以捕获正式 Cursor Map 失败。
			const bool savedDiagnostics = StartupEnvironmentDiagnosticsEnabled();
			SetStartupEnvironmentDiagnosticsEnabled(true);
			struct DiagnosticsRestore
			{
				bool enabled;
				~DiagnosticsRestore() { SetStartupEnvironmentDiagnosticsEnabled(enabled); }
			} diagnosticsRestore{ savedDiagnostics };
			struct HiddenWindowOwner
			{
				HWND window = nullptr;
				~HiddenWindowOwner() { if (window) DestroyWindow(window); }
			} owner;
			// 与产品普通 HWND swapchain 同类，但永不 Show/激活，不创建产品主窗或写配置。
			owner.window = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
				L"STATIC", L"Inkeys Draw3 pixel probe", WS_POPUP,
				-32000, -32000, size, size, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
			if (!owner.window)
			{
				logResult("CreateHiddenWindow", HRESULT_FROM_WIN32(GetLastError()));
				return 1;
			}
			std::fprintf(stderr, "[Draw3PixelTest] hidden_hwnd=%p visible=%d size=%u\n",
				static_cast<void*>(owner.window), IsWindowVisible(owner.window), size);
			ComPtr<ID3D11Device> device;
			ComPtr<ID3D11DeviceContext> context;
			D3D_FEATURE_LEVEL actualLevel = D3D_FEATURE_LEVEL_11_0;
			constexpr D3D_FEATURE_LEVEL requestedLevel[] = { D3D_FEATURE_LEVEL_11_0 };
			const HRESULT deviceResult = D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
				requestedLevel, ARRAYSIZE(requestedLevel), D3D11_SDK_VERSION,
				device.GetAddressOf(), &actualLevel, context.GetAddressOf());
			logResult(driver == D3D_DRIVER_TYPE_HARDWARE ? "D3D11CreateDevice.Hardware.FL11_0" : "D3D11CreateDevice.WARP.FL11_0", deviceResult);
			if (FAILED(deviceResult) || !device || !context)
			{
				// 硬件探针不暗中回退 WARP；只有明确不可用的 HRESULT 才返回独立 exit=3。
				const bool unavailable = driver == D3D_DRIVER_TYPE_HARDWARE &&
					(deviceResult == DXGI_ERROR_UNSUPPORTED || deviceResult == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE);
				std::fprintf(stderr, "[Draw3PixelTest] driver=%s status=%s hr=0x%08X reason=%s\n", driverName,
					unavailable ? "unavailable" : "init-error", static_cast<unsigned int>(deviceResult),
					unavailable ? "hardware-fl11-unavailable" : "device-initialization-failed");
				return unavailable ? 3 : 1;
			}
			std::fprintf(stderr, "[Draw3PixelTest] driver=%s status=ready feature=0x%X\n", driverName, actualLevel);
			D3D11_FEATURE_DATA_D3D11_OPTIONS options = {};
			const HRESULT optionsResult = device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS,
				&options, sizeof(options));
			std::fprintf(stderr,
				"[Draw3PixelTest] feature=0x%X options_hr=0x%08X srv_no_overwrite=%d\n",
				actualLevel, static_cast<unsigned int>(optionsResult),
				SUCCEEDED(optionsResult) && options.MapNoOverwriteOnDynamicBufferSRV != FALSE);
			ComPtr<IDXGIDevice> dxgiDevice;
			ComPtr<IDXGIAdapter> adapter;
			ComPtr<IDXGIFactory2> factory;
			ComPtr<IDXGISwapChain1> swapChain;
			if (logResult("QueryIDXGIDevice", device.As(&dxgiDevice)) &&
				logResult("GetAdapter", dxgiDevice->GetAdapter(adapter.GetAddressOf())) &&
				logResult("GetFactory2", adapter->GetParent(__uuidof(IDXGIFactory2),
					reinterpret_cast<void**>(factory.GetAddressOf()))))
			{
				DXGI_SWAP_CHAIN_DESC1 description = {};
				description.Width = size;
				description.Height = size;
				description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				description.SampleDesc.Count = 1;
				description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
				description.BufferCount = 2;
				description.Scaling = DXGI_SCALING_STRETCH;
				description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
				description.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
				logResult("CreateSwapChainForHwnd.ordinary", factory->CreateSwapChainForHwnd(
					device.Get(), owner.window, &description, nullptr, nullptr, swapChain.GetAddressOf()));
				if (swapChain && logResult("GetSwapChainDesc1", swapChain->GetDesc1(&description)))
					std::fprintf(stderr,
						"[Draw3PixelTest] swapchain width=%u height=%u format=%u effect=%u alpha=%u flags=0x%X buffers=%u\n",
						description.Width, description.Height, description.Format, description.SwapEffect,
						description.AlphaMode, description.Flags, description.BufferCount);
			}
			if (adapter)
			{
				// 记录设备真正返回的适配器，避免仅凭 requested driver 推断硬件身份。
				DXGI_ADAPTER_DESC description = {};
				if (logResult("GetActualAdapterDesc", adapter->GetDesc(&description)))
				{
					char adapterName[512] = {};
					WideCharToMultiByte(CP_UTF8, 0, description.Description, -1, adapterName, sizeof(adapterName), nullptr, nullptr);
					std::fprintf(stderr, "[Draw3PixelTest] actual_adapter=%s vendor=0x%04X device=0x%04X driver=%s\n",
						adapterName, description.VendorId, description.DeviceId, driverName);
				}
			}
			InkRenderer renderer;
			struct RendererCleanup
			{
				InkRenderer& renderer;
				ID3D11DeviceContext* context;
				~RendererCleanup() { context->ClearState(); renderer.ReleaseResources(); }
			} cleanup{ renderer, context.Get() };
			ComPtr<ID3D11Texture2D> backBuffer;
			ComPtr<ID3D11RenderTargetView> backRtv;
			if (swapChain && logResult("GetBuffer0", swapChain->GetBuffer(0,
				__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(backBuffer.GetAddressOf()))))
				logResult("CreateBackBufferRTV", device->CreateRenderTargetView(backBuffer.Get(),
					nullptr, backRtv.GetAddressOf()));
			ComPtr<ID3D11Texture2D> offscreen;
			ComPtr<ID3D11RenderTargetView> offscreenRtv;
			D3D11_TEXTURE2D_DESC textureDescription = {};
			textureDescription.Width = size;
			textureDescription.Height = size;
			textureDescription.MipLevels = 1;
			textureDescription.ArraySize = 1;
			textureDescription.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			textureDescription.SampleDesc.Count = 1;
			textureDescription.Usage = D3D11_USAGE_DEFAULT;
			textureDescription.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			if (logResult("CreateOffscreenBGRA", device->CreateTexture2D(&textureDescription,
				nullptr, offscreen.GetAddressOf())))
				logResult("CreateOffscreenRTV", device->CreateRenderTargetView(offscreen.Get(),
					nullptr, offscreenRtv.GetAddressOf()));
			enum class PixelExpectation { Clear, Cursor, Constant, Fields, Capture };
			const auto readPixels = [&](const char* name, ID3D11Texture2D* source,
				ID3D11RenderTargetView* rtv, PixelExpectation expectation, bool emitResult = true,
				std::vector<unsigned char>* captured = nullptr) -> bool
			{
				if (!source || !rtv) { logResult(name, E_POINTER); return false; }
				ComPtr<ID3D11Resource> rtvResource;
				rtv->GetResource(rtvResource.GetAddressOf());
				ComPtr<IUnknown> rtvIdentity, sourceIdentity;
				rtvResource.As(&rtvIdentity);
				source->QueryInterface(IID_PPV_ARGS(sourceIdentity.GetAddressOf()));
				const bool identityMatches = rtvIdentity && rtvIdentity.Get() == sourceIdentity.Get();
				D3D11_TEXTURE2D_DESC description = {};
				source->GetDesc(&description);
				std::fprintf(stderr,
					"[Draw3PixelTest] case=%s texture=%p rtv_texture=%p identity=%d width=%u height=%u format=%u bind=0x%X\n",
					name, static_cast<void*>(source), static_cast<void*>(rtvResource.Get()),
					identityMatches, description.Width, description.Height, description.Format, description.BindFlags);
				description.Usage = D3D11_USAGE_STAGING;
				description.BindFlags = 0;
				description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
				description.MiscFlags = 0;
				ComPtr<ID3D11Texture2D> staging;
				if (!logResult("CreateReadback", device->CreateTexture2D(&description, nullptr,
					staging.GetAddressOf()))) return false;
				ComPtr<ID3D11Query> completed;
				const D3D11_QUERY_DESC queryDescription = { D3D11_QUERY_EVENT, 0 };
				if (!logResult("CreateReadbackEvent", device->CreateQuery(&queryDescription,
					completed.GetAddressOf()))) return false;
				context->OMSetRenderTargets(0, nullptr, nullptr);
				context->CopyResource(staging.Get(), source);
				context->End(completed.Get());
				context->Flush();
				const auto deadline = std::chrono::steady_clock::now() + 3s;
				BOOL ready = FALSE;
				HRESULT waitResult = S_FALSE;
				do
				{
					waitResult = context->GetData(completed.Get(), &ready, sizeof(ready),
						D3D11_ASYNC_GETDATA_DONOTFLUSH);
					if (waitResult != S_FALSE) break;
					std::this_thread::sleep_for(1ms);
				} while (std::chrono::steady_clock::now() < deadline);
				if (waitResult != S_OK || !ready)
				{
					logResult("ReadbackEvent.wait", waitResult == S_FALSE ? HRESULT_FROM_WIN32(WAIT_TIMEOUT) : waitResult);
					return false;
				}
				D3D11_MAPPED_SUBRESOURCE mapped = {};
				if (!logResult("MapReadback", context->Map(staging.Get(), 0, D3D11_MAP_READ,
					D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped))) return false;
				if (mapped.RowPitch < description.Width * 4)
				{
					context->Unmap(staging.Get(), 0);
					return false;
				}
				if (captured) captured->resize(description.Width * description.Height * 4);
				unsigned alphaNonzero = 0, rgbNonzero = 0, wrongClearPixels = 0, wrongFieldAlpha = 0;
				std::array<unsigned, 3> fieldErrorUnion = {}; // R/G/B 分别编码样式、VS 字段、PS b0 错误。
				std::array<unsigned, 4> maximum = {}, center = {}, corner = {};
				constexpr unsigned expected[] = { 64, 32, 16, 128 };
				for (UINT y = 0; y < description.Height; ++y)
				{
					const auto* row = static_cast<const unsigned char*>(mapped.pData) + y * mapped.RowPitch;
					for (UINT x = 0; x < description.Width; ++x)
					{
						const auto* pixel = row + x * 4;
						if (captured) std::memcpy(captured->data() + (y * description.Width + x) * 4, pixel, 4);
						alphaNonzero += pixel[3] != 0;
						rgbNonzero += (pixel[0] | pixel[1] | pixel[2]) != 0;
						if (expectation == PixelExpectation::Fields && pixel[3] != 0)
						{
							wrongFieldAlpha += pixel[3] != 255;
							for (unsigned channel = 0; channel < 3; ++channel)
								fieldErrorUnion[channel] |= pixel[2 - channel];
						}
						bool wrong = false;
						for (unsigned channel = 0; channel < 4; ++channel)
						{
							if (pixel[channel] > maximum[channel]) maximum[channel] = pixel[channel];
							if (x == size / 2 && y == size / 2) center[channel] = pixel[channel];
							if (x == 0 && y == 0) corner[channel] = pixel[channel];
							wrong |= std::abs(static_cast<int>(pixel[channel]) - static_cast<int>(expected[channel])) > 1;
						}
						wrongClearPixels += expectation == PixelExpectation::Clear && wrong;
					}
				}
				context->Unmap(staging.Get(), 0);
				bool validCursor = alphaNonzero > 100 && rgbNonzero > 100 &&
					center[3] >= 120 && center[3] <= 130 && corner[3] == 0;
				for (unsigned channel = 0; channel < 3; ++channel)
					validCursor &= std::abs(static_cast<int>(center[channel]) - static_cast<int>(center[3])) <= 1;
				const bool validFields = alphaNonzero > 100 && center[3] == 255 && corner[3] == 0 &&
					wrongFieldAlpha == 0 && (fieldErrorUnion[0] | fieldErrorUnion[1] | fieldErrorUnion[2]) == 0;
				const bool passed = identityMatches && (expectation == PixelExpectation::Capture ? true :
					expectation == PixelExpectation::Clear ? wrongClearPixels == 0 :
					expectation == PixelExpectation::Fields ? validFields :
					expectation == PixelExpectation::Constant ? validCursor && alphaNonzero == 36 * 36 : validCursor);
				std::fprintf(stderr,
					"[Draw3PixelTest] case=%s alpha_nonzero=%u rgb_nonzero=%u max_bgra=(%u,%u,%u,%u) center_bgra=(%u,%u,%u,%u) corner_bgra=(%u,%u,%u,%u) clear_mismatch=%u %s=%s\n",
					name, alphaNonzero, rgbNonzero, maximum[0], maximum[1], maximum[2], maximum[3],
					center[0], center[1], center[2], center[3], corner[0], corner[1], corner[2], corner[3],
					wrongClearPixels, emitResult ? "result" : "pixel_status", passed ? "PASS" : "FAIL");
				if (expectation == PixelExpectation::Fields)
					std::fprintf(stderr, "[Draw3PixelTest] case=%s field_error_rgb_union=(0x%02X,0x%02X,0x%02X) wrong_opaque_alpha=%u\n",
						name, fieldErrorUnion[0], fieldErrorUnion[1], fieldErrorUnion[2], wrongFieldAlpha);
				return passed;
			};
			const float color[] = { 16.0f / 255.0f, 32.0f / 255.0f, 64.0f / 255.0f, 128.0f / 255.0f };
			const auto clearProbe = [&](const char* name, ID3D11Texture2D* texture, ID3D11RenderTargetView* rtv)
			{
				if (rtv) context->ClearRenderTargetView(rtv, color);
				++productionCases;
				if (!readPixels(name, texture, rtv, PixelExpectation::Clear)) ++failures;
			};
			clearProbe("backbuffer.clear", backBuffer.Get(), backRtv.Get());
			clearProbe("offscreen.clear", offscreen.Get(), offscreenRtv.Get());
			// 隔离 fixture 不读取产品配置；显式固定兼容策略，避免依赖 Init 默认参数。
			const bool initialized = swapChain && renderer.Init(device.Get(), context.Get(), swapChain.Get(), size, size, driver, true);
			std::fprintf(stderr, "[Draw3PixelTest] renderer_init=%d vs=%p ps=%p ink_buffer=%p global_cb=%p srv=%p\n",
				initialized, static_cast<void*>(renderer.vertexShader.Get()), static_cast<void*>(renderer.pixelShader.Get()),
				static_cast<void*>(renderer.inkDataBuffer.Get()), static_cast<void*>(renderer.globalCB.Get()),
				static_cast<void*>(renderer.inkDataSRV.Get()));
			if (!initialized) ++failures;
			else
			{
				const auto originalTexture = renderer.backBufferTexture;
				const auto originalRtv = renderer.backBufferRTV;
				const auto originalBlend = renderer.operatorResolveBlendState;
				const auto originalPixelShader = renderer.pixelShader;
				ComPtr<ID3D11BlendState> noBlend;
				D3D11_BLEND_DESC blendDescription = {};
				blendDescription.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				logResult("CreateComparisonBlendDisabled", device->CreateBlendState(&blendDescription, noBlend.GetAddressOf()));
				DrawingCursorVisual visual;
				visual.visible = true;
				visual.x = visual.y = size * 0.5f;
				visual.appearance.width = visual.appearance.height = 32.0f;
				visual.appearance.red = visual.appearance.green = visual.appearance.blue = 1.0f;
				visual.appearance.opacity = 0.5f;
				visual.appearance.fillAlpha = 1.0f;
				// 字段校验 shader 的固定预期与此独立 fixture 一致，不改变生产光标外观。
				visual.appearance.outlineWidth = 0.5f;
				visual.appearance.outlineRed = visual.appearance.outlineGreen = visual.appearance.outlineBlue = 184.0f / 255.0f;
				const auto drawProbe = [&](const char* name, ID3D11Texture2D* texture,
					ID3D11RenderTargetView* rtv, bool comparison, ID3D11PixelShader* overrideShader = nullptr,
					PixelExpectation expectation = PixelExpectation::Cursor, bool emitResult = true,
					std::vector<unsigned char>* captured = nullptr) -> bool
				{
					if (!comparison && !overrideShader) ++productionCases;
					if (!texture || !rtv || (comparison && !noBlend))
					{
						logResult(name, E_POINTER);
						if (!comparison && !overrideShader) ++failures;
						return false;
					}
					// 修改的是独立 probe renderer；正式 Draw 内会重绑 OM，故比较态从持有字段替换。
					renderer.backBufferTexture = texture;
					renderer.backBufferRTV = rtv;
					renderer.operatorResolveBlendState = comparison ? noBlend : originalBlend;
					if (overrideShader) renderer.pixelShader = overrideShader;
					renderer.SetScreenSize(static_cast<float>(size), static_cast<float>(size));
					const float transparent[] = { 0, 0, 0, 0 };
					context->ClearRenderTargetView(rtv, transparent);
					ComPtr<ID3D11Query> statistics;
					const D3D11_QUERY_DESC queryDescription = { D3D11_QUERY_PIPELINE_STATISTICS, 0 };
					if (logResult("CreatePipelineStatistics", device->CreateQuery(&queryDescription, statistics.GetAddressOf())))
						context->Begin(statistics.Get());
					renderer.DrawTransientDrawingCursor(visual);
					if (statistics) context->End(statistics.Get());
					D3D11_VIEWPORT viewport = {};
					UINT viewportCount = 1;
					context->RSGetViewports(&viewportCount, &viewport);
					std::fprintf(stderr,
						"[Draw3PixelTest] case=%s viewport_count=%u viewport=(%.1f,%.1f,%.1f,%.1f,%.1f,%.1f) cpu_size=(%.1f,%.1f) comparison=%d ps=%p\n",
						name, viewportCount, viewport.TopLeftX, viewport.TopLeftY, viewport.Width,
						viewport.Height, viewport.MinDepth, viewport.MaxDepth,
						renderer.viewportWidth, renderer.viewportHeight, comparison, static_cast<void*>(renderer.pixelShader.Get()));
					const bool passed = readPixels(name, texture, rtv, expectation, emitResult, captured);
					if (!passed && !comparison && !overrideShader) ++failures;
					if (statistics)
					{
						D3D11_QUERY_DATA_PIPELINE_STATISTICS data = {};
						const auto statisticsDeadline = std::chrono::steady_clock::now() + 3s;
						HRESULT result = S_FALSE;
						do
						{
							result = context->GetData(statistics.Get(), &data, sizeof(data), D3D11_ASYNC_GETDATA_DONOTFLUSH);
							if (result != S_FALSE) break;
							std::this_thread::sleep_for(1ms);
						} while (std::chrono::steady_clock::now() < statisticsDeadline);
						std::fprintf(stderr,
							"[Draw3PixelTest] case=%s statistics_hr=0x%08X ia_vertices=%llu vs_invocations=%llu ps_invocations=%llu\n",
							name, static_cast<unsigned int>(result), data.IAVertices, data.VSInvocations, data.PSInvocations);
					}
					renderer.backBufferTexture = originalTexture;
					renderer.backBufferRTV = originalRtv;
					renderer.operatorResolveBlendState = originalBlend;
					renderer.pixelShader = originalPixelShader;
					return passed;
				};
				drawProbe("backbuffer.cursor.production", backBuffer.Get(), backRtv.Get(), false);
				drawProbe("offscreen.cursor.production", offscreen.Get(), offscreenRtv.Get(), false);
				drawProbe("backbuffer.cursor.blend_disabled", backBuffer.Get(), backRtv.Get(), true);
				drawProbe("offscreen.cursor.blend_disabled", offscreen.Get(), offscreenRtv.Get(), true);
				// 在任何对照重上传前检查正式 Draw 已写入的字节；只复制已定义的 b0/t0 部分。
				const auto readUploaded = [&](const char* name, ID3D11Buffer* source, const void* expected, UINT bytes)
				{
					++diagnosticCases;
					bool copiedBytesReadable = false;
					const auto check = [&]() -> bool
					{
						std::fprintf(stderr, "[Draw3PixelTest] case=%s bytes=%u\n", name, bytes);
						if (!source) { logResult(name, E_POINTER); return false; }
						D3D11_BUFFER_DESC description = {};
						description.ByteWidth = bytes;
						description.Usage = D3D11_USAGE_STAGING;
						description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
						ComPtr<ID3D11Buffer> staging;
						if (!logResult("CreateBufferReadback", device->CreateBuffer(&description, nullptr,
							staging.GetAddressOf()))) return false;
						ComPtr<ID3D11Query> completed;
						const D3D11_QUERY_DESC queryDescription = { D3D11_QUERY_EVENT, 0 };
						if (!logResult("CreateBufferReadbackEvent", device->CreateQuery(&queryDescription,
							completed.GetAddressOf()))) return false;
						const D3D11_BOX region = { 0, 0, 0, bytes, 1, 1 };
						context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, 0, &region);
						context->End(completed.Get());
						context->Flush();
						const auto deadline = std::chrono::steady_clock::now() + 3s;
						BOOL ready = FALSE;
						HRESULT result = S_FALSE;
						do
						{
							result = context->GetData(completed.Get(), &ready, sizeof(ready), D3D11_ASYNC_GETDATA_DONOTFLUSH);
							if (result != S_FALSE) break;
							std::this_thread::sleep_for(1ms);
						} while (std::chrono::steady_clock::now() < deadline);
						if (result != S_OK || !ready)
						{
							logResult("BufferReadbackEvent.wait", result == S_FALSE ? HRESULT_FROM_WIN32(WAIT_TIMEOUT) : result);
							return false;
						}
						D3D11_MAPPED_SUBRESOURCE mapped = {};
						if (!logResult("MapBufferReadback", context->Map(staging.Get(), 0, D3D11_MAP_READ,
							D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped))) return false;
						const bool matches = std::memcmp(mapped.pData, expected, bytes) == 0;
						const auto printWords = [&](const char* label, const void* data)
						{
							std::fprintf(stderr, "[Draw3PixelTest] case=%s %s_words=", name, label);
							for (UINT offset = 0; offset < bytes; offset += sizeof(UINT))
							{
								UINT word = 0;
								std::memcpy(&word, static_cast<const unsigned char*>(data) + offset, sizeof(word));
								std::fprintf(stderr, "%s%08X", offset == 0 ? "" : ",", word);
							}
							std::fprintf(stderr, "\n");
						};
						printWords("expected", expected);
						printWords("actual", mapped.pData);
						context->Unmap(staging.Get(), 0);
						copiedBytesReadable = true;
						return matches;
					};
					const bool passed = check();
					std::fprintf(stderr, "[Draw3PixelTest] case=%s result=%s\n", name,
						passed ? "PASS" : copiedBytesReadable ? "FAIL" : "ERROR");
					if (!passed) ++diagnosticFailures;
				};
				struct ProbeConstants
				{
					float width, height, shape;
					UINT offset;
					float color[4];
					UINT operation;
					float outline[3];
				};
				static_assert(sizeof(ProbeConstants) == 48);
				const ProbeConstants expectedConstants = { 128, 128, 4, 0, { 1, 1, 1, 0.5f }, 0,
					{ visual.appearance.outlineRed, visual.appearance.outlineGreen, visual.appearance.outlineBlue } };
				const InkPoint expectedInk[] = { { 64, 64, 16, 16 }, { visual.appearance.outlineWidth, 1, 0, 0 } };
				readUploaded("upload.b0", renderer.globalCB.Get(), &expectedConstants, sizeof(expectedConstants));
				readUploaded("upload.t0", renderer.inkDataBuffer.Get(), expectedInk, sizeof(expectedInk));
				ComPtr<ID3D11PixelShader> constantShader, fieldShader, cursorShader;
				using namespace Draw3PixelDiagnosticShaders;
				logResult("CreateDiagnosticPS.ConstantOutput", device->CreatePixelShader(ConstantOutput,
					sizeof(ConstantOutput), nullptr, constantShader.GetAddressOf()));
				logResult("CreateDiagnosticPS.ValidateFields", device->CreatePixelShader(ValidateFields,
					sizeof(ValidateFields), nullptr, fieldShader.GetAddressOf()));
				logResult("CreateDiagnosticPS.CursorOnly", device->CreatePixelShader(CursorOnly,
					sizeof(CursorOnly), nullptr, cursorShader.GetAddressOf()));
				const auto shaderProbe = [&](const char* name, ID3D11PixelShader* shader, bool comparison, PixelExpectation expectation)
				{
					++diagnosticCases;
					if (!shader)
					{
						std::fprintf(stderr, "[Draw3PixelTest] case=%s result=ERROR stage=diagnostic-shader-unavailable\n", name);
						++diagnosticFailures;
						return;
					}
					if (!drawProbe(name, offscreen.Get(), offscreenRtv.Get(), comparison, shader, expectation)) ++diagnosticFailures;
				};
				shaderProbe("diagnostic.constant.blend_disabled", constantShader.Get(), true, PixelExpectation::Constant);
				shaderProbe("diagnostic.constant.production_blend", constantShader.Get(), false, PixelExpectation::Constant);
				shaderProbe("diagnostic.fields.blend_disabled", fieldShader.Get(), true, PixelExpectation::Fields);
				shaderProbe("diagnostic.cursor_only.blend_disabled", cursorShader.Get(), true, PixelExpectation::Cursor);
				shaderProbe("diagnostic.cursor_only.production_blend", cursorShader.Get(), false, PixelExpectation::Cursor);
				// 成功精简 PS 后交错恢复正式 PS，排除暖机/先后状态；结果不覆盖正式四项退出判定。
				ComPtr<ID3D11PixelShader> recompiledShader, entryShader, aheadShader;
				const auto createSequenceShader = [&](const char* name, const unsigned char* bytes,
					SIZE_T byteCount, const char* hash, ComPtr<ID3D11PixelShader>& shader)
				{
					std::fprintf(stderr, "[Draw3PixelTest] sequence_shader=%s sha256=%s bytes=%zu\n",
						name, hash, byteCount);
					logResult(name, device->CreatePixelShader(bytes, byteCount, nullptr, shader.GetAddressOf()));
				};
				const auto sequenceProbe = [&](const char* name, ID3D11PixelShader* shader, PixelExpectation expectation)
				{
					++sequenceCases;
					if (!shader)
					{
						std::fprintf(stderr, "[Draw3PixelTest] case=%s result=ERROR stage=sequence-shader-unavailable\n", name);
						++sequenceFailures;
						return;
					}
					// 全部序列保持同一 offscreen、生产 VS/上传和正式混合，仅改变独立 renderer 的 PS。
					if (!drawProbe(name, offscreen.Get(), offscreenRtv.Get(), false, shader, expectation)) ++sequenceFailures;
				};
				std::fprintf(stderr, "[Draw3PixelTest] sequence_shader=OriginalProduction expected_resource_sha256=%s\n",
					ProductionPixelSha256);
				sequenceProbe("sequence.original_after_cursor_only", originalPixelShader.Get(), PixelExpectation::Cursor);
				createSequenceShader("FullRecompiled", FullRecompiled, sizeof(FullRecompiled),
					FullRecompiledSha256, recompiledShader);
				createSequenceShader("FullCursorEntryConstant", FullCursorEntryConstant, sizeof(FullCursorEntryConstant),
					FullCursorEntryConstantSha256, entryShader);
				createSequenceShader("FullCursorAhead", FullCursorAhead, sizeof(FullCursorAhead),
					FullCursorAheadSha256, aheadShader);
				sequenceProbe("sequence.full_recompiled", recompiledShader.Get(), PixelExpectation::Cursor);
				sequenceProbe("sequence.full_cursor_entry_constant", entryShader.Get(), PixelExpectation::Constant);
				sequenceProbe("sequence.full_cursor_ahead", aheadShader.Get(), PixelExpectation::Cursor);
				sequenceProbe("sequence.original_final", originalPixelShader.Get(), PixelExpectation::Cursor);
				// 全矩阵只绑定独立已初始化 dummy；不改正式资源、shader 或正常绘制行为。
				struct MatrixBindingSnapshot
				{
					ID3D11DeviceContext* context;
					std::array<ComPtr<ID3D11Buffer>, 3> buffers;
					std::array<ComPtr<ID3D11ShaderResourceView>, 14> resources;
					ComPtr<ID3D11SamplerState> sampler;
					explicit MatrixBindingSnapshot(ID3D11DeviceContext* value) : context(value)
					{
						for (UINT index = 0; index < buffers.size(); ++index)
							context->PSGetConstantBuffers(index + 1, 1, buffers[index].GetAddressOf());
						for (UINT index = 0; index < resources.size(); ++index)
							context->PSGetShaderResources(index + 1, 1, resources[index].GetAddressOf());
						context->PSGetSamplers(0, 1, sampler.GetAddressOf());
					}
					void Restore() const
					{
						for (UINT index = 0; index < buffers.size(); ++index)
						{
							auto* value = buffers[index].Get();
							context->PSSetConstantBuffers(index + 1, 1, &value);
						}
						for (UINT index = 0; index < resources.size(); ++index)
						{
							auto* value = resources[index].Get();
							context->PSSetShaderResources(index + 1, 1, &value);
						}
						auto* value = sampler.Get();
						context->PSSetSamplers(0, 1, &value);
					}
					~MatrixBindingSnapshot() { Restore(); }
				} matrixSnapshot(context.Get());
				std::array<ComPtr<ID3D11Buffer>, 3> zeroBuffers;
				ComPtr<ID3D11Buffer> finiteLaserBuffer;
				ComPtr<ID3D11Texture2D> dummy2d, dummyArray;
				ComPtr<ID3D11ShaderResourceView> dummy2dSrv, dummyArraySrv;
				const std::array<float, 28> zeroConstants = {};
				const std::array<float, 28> finiteLaserConstants = {
					0.33f, 1.0f, 5.0f, 1.0f,
					0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f,
					0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f,
					0.5f, 0.5f, 0.5f, 0.5f, 1.0f, 1.0f, 0.0f, 1.0f };
				const UINT constantSizes[] = { 112, 48, 48 };
				const auto createMatrixBuffer = [&](const char* name, UINT bytes, const void* values, ComPtr<ID3D11Buffer>& buffer)
				{
					D3D11_BUFFER_DESC description = {};
					description.ByteWidth = bytes;
					description.Usage = D3D11_USAGE_IMMUTABLE;
					description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
					const D3D11_SUBRESOURCE_DATA initial = { values, 0, 0 };
					return logResult(name, device->CreateBuffer(&description, &initial, buffer.GetAddressOf()));
				};
				for (UINT index = 0; index < zeroBuffers.size(); ++index)
					createMatrixBuffer("CreateMatrixZeroCB", constantSizes[index], zeroConstants.data(), zeroBuffers[index]);
				createMatrixBuffer("CreateMatrixFiniteLaserCB", 112, finiteLaserConstants.data(), finiteLaserBuffer);
				std::fprintf(stderr, "[Draw3PixelTest] dummy_cb_init=immutable_zero sizes=(112,48,48) finite_laser_radii=(.33,1,5,1) parameters=(1,1,0,1)\n");
				const auto createMatrixTexture = [&](bool array, ComPtr<ID3D11Texture2D>& texture, ComPtr<ID3D11ShaderResourceView>& srv)
				{
					D3D11_TEXTURE2D_DESC description = {};
					description.Width = description.Height = description.MipLevels = 1;
					description.ArraySize = array ? 2 : 1;
					description.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
					description.SampleDesc.Count = 1;
					description.Usage = D3D11_USAGE_IMMUTABLE;
					description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
					const float zeroPixel[4] = {};
					const D3D11_SUBRESOURCE_DATA initial[] = { { zeroPixel, 16, 16 }, { zeroPixel, 16, 16 } };
					if (!logResult(array ? "CreateMatrixArrayZero" : "CreateMatrix2dZero", device->CreateTexture2D(
						&description, initial, texture.GetAddressOf()))) return false;
					D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
					view.Format = description.Format;
					view.ViewDimension = array ? D3D11_SRV_DIMENSION_TEXTURE2DARRAY : D3D11_SRV_DIMENSION_TEXTURE2D;
					if (array) { view.Texture2DArray.MipLevels = 1; view.Texture2DArray.ArraySize = 2; }
					else view.Texture2D.MipLevels = 1;
					return logResult(array ? "CreateMatrixArraySRV" : "CreateMatrix2dSRV",
						device->CreateShaderResourceView(texture.Get(), &view, srv.GetAddressOf()));
				};
				createMatrixTexture(false, dummy2d, dummy2dSrv);
				createMatrixTexture(true, dummyArray, dummyArraySrv);
				constexpr UINT texture2dSlots[] = { 1, 2, 4, 5, 6, 7, 9, 14 };
				constexpr UINT arraySlots[] = { 10, 11, 12, 13 };
				// mask 位分别为 sampler / CB1..3 / Texture2D / Texture2DArray，16组穷举。
				const auto applyMatrixBindings = [&](UINT mask, bool finite) -> bool
				{
					matrixSnapshot.Restore();
					if ((mask & 1) && !renderer.operatorSampler) return false;
					if (mask & 1) { auto* value = renderer.operatorSampler.Get(); context->PSSetSamplers(0, 1, &value); }
					if (mask & 2)
					{
						for (UINT index = 0; index < zeroBuffers.size(); ++index)
						{
							auto* value = finite && index == 0 ? finiteLaserBuffer.Get() : zeroBuffers[index].Get();
							if (!value) return false;
							context->PSSetConstantBuffers(index + 1, 1, &value);
						}
					}
					if ((mask & 4) && !dummy2dSrv) return false;
					if (mask & 4) for (UINT slot : texture2dSlots) { auto* value = dummy2dSrv.Get(); context->PSSetShaderResources(slot, 1, &value); }
					if ((mask & 8) && !dummyArraySrv) return false;
					if (mask & 8) for (UINT slot : arraySlots) { auto* value = dummyArraySrv.Get(); context->PSSetShaderResources(slot, 1, &value); }
					return true;
				};
				const auto checkMatrixBindings = [&](const char* name, UINT mask, bool finite, ID3D11PixelShader* shader) -> bool
				{
					bool matched = true;
					ComPtr<ID3D11PixelShader> actualShader;
					ComPtr<ID3D11Buffer> actualGlobal;
					ComPtr<ID3D11SamplerState> actualSampler;
					context->PSGetShader(actualShader.GetAddressOf(), nullptr, nullptr);
					context->PSGetConstantBuffers(0, 1, actualGlobal.GetAddressOf());
					context->PSGetSamplers(0, 1, actualSampler.GetAddressOf());
					matched &= actualShader.Get() == shader && actualGlobal.Get() == renderer.globalCB.Get() &&
						actualSampler.Get() == ((mask & 1) ? renderer.operatorSampler.Get() : matrixSnapshot.sampler.Get());
					std::fprintf(stderr, "[Draw3PixelTest] case=%s binding_mask=%u finite_cb=%u actual_ps=%p actual_b0=%p actual_s0=%p\n",
						name, mask, finite, static_cast<void*>(actualShader.Get()), static_cast<void*>(actualGlobal.Get()), static_cast<void*>(actualSampler.Get()));
					for (UINT index = 0; index < zeroBuffers.size(); ++index)
					{
						ComPtr<ID3D11Buffer> actual;
						context->PSGetConstantBuffers(index + 1, 1, actual.GetAddressOf());
						auto* expected = (mask & 2) ? (finite && index == 0 ? finiteLaserBuffer.Get() : zeroBuffers[index].Get()) : matrixSnapshot.buffers[index].Get();
						D3D11_BUFFER_DESC description = {};
						if (actual) actual->GetDesc(&description);
						matched &= actual.Get() == expected && (!(mask & 2) || description.ByteWidth == constantSizes[index]);
						std::fprintf(stderr, "[Draw3PixelTest] case=%s actual_cb%u=%p bytes=%u expected=%p\n", name, index + 1,
							static_cast<void*>(actual.Get()), description.ByteWidth, static_cast<void*>(expected));
					}
					ComPtr<IUnknown> targetIdentity;
					offscreen.As(&targetIdentity);
					for (UINT slot = 1; slot <= matrixSnapshot.resources.size(); ++slot)
					{
						ComPtr<ID3D11ShaderResourceView> actual;
						context->PSGetShaderResources(slot, 1, actual.GetAddressOf());
						bool is2d = false, isArray = false;
						for (UINT value : texture2dSlots) is2d |= value == slot;
						for (UINT value : arraySlots) isArray |= value == slot;
						auto* expected = is2d && (mask & 4) ? dummy2dSrv.Get() : isArray && (mask & 8) ? dummyArraySrv.Get() : matrixSnapshot.resources[slot - 1].Get();
						D3D11_SHADER_RESOURCE_VIEW_DESC description = {};
						ComPtr<ID3D11Resource> resource;
						ComPtr<IUnknown> identity;
						if (actual) { actual->GetDesc(&description); actual->GetResource(resource.GetAddressOf()); resource.As(&identity); }
						const bool alias = identity && identity.Get() == targetIdentity.Get();
						matched &= actual.Get() == expected && !alias;
						if (is2d && (mask & 4)) matched &= description.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D;
						if (isArray && (mask & 8)) matched &= description.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY && description.Texture2DArray.ArraySize == 2;
						std::fprintf(stderr, "[Draw3PixelTest] case=%s actual_t%u=%p resource=%p dimension=%u format=%u target_alias=%u expected=%p\n",
							name, slot, static_cast<void*>(actual.Get()), static_cast<void*>(resource.Get()), description.ViewDimension,
							description.Format, alias, static_cast<void*>(expected));
					}
					std::fprintf(stderr, "[Draw3PixelTest] case=%s binding_status=%s\n", name, matched ? "PASS" : "FAIL");
					return matched;
				};
				const auto matrixProbe = [&](const char* name, ID3D11PixelShader* shader, PixelExpectation expectation, UINT mask, bool finite = false)
				{
					++matrixCases;
					if (!shader || !applyMatrixBindings(mask, finite))
					{
						std::fprintf(stderr, "[Draw3PixelTest] case=%s result=ERROR stage=matrix-resource-unavailable\n", name);
						++matrixFailures;
						matrixSnapshot.Restore();
						return;
					}
					const bool pixelsPassed = drawProbe(name, offscreen.Get(), offscreenRtv.Get(), false, shader, expectation, false);
					const bool bindingsPassed = checkMatrixBindings(name, mask, finite, shader);
					std::fprintf(stderr, "[Draw3PixelTest] case=%s result=%s pixel_status=%s binding_status=%s\n",
						name, pixelsPassed && bindingsPassed ? "PASS" : "FAIL",
						pixelsPassed ? "PASS" : "FAIL", bindingsPassed ? "PASS" : "FAIL");
					if (!pixelsPassed || !bindingsPassed) ++matrixFailures;
					matrixSnapshot.Restore();
				};
				struct MatrixShader
				{
					const char* name;
					const unsigned char* bytes;
					SIZE_T byteCount;
					const char* hash;
					PixelExpectation expectation;
					ComPtr<ID3D11PixelShader> shader;
				};
				MatrixShader matrixShaders[] = {
					{ "CompactIntegerRoute", CompactIntegerRoute, sizeof(CompactIntegerRoute), CompactIntegerRouteSha256, PixelExpectation::Constant, {} },
					{ "CompactFloatRoute", CompactFloatRoute, sizeof(CompactFloatRoute), CompactFloatRouteSha256, PixelExpectation::Constant, {} },
					{ "FullEarlyConstant", FullEarlyConstant, sizeof(FullEarlyConstant), FullEarlyConstantSha256, PixelExpectation::Constant, {} },
					{ "FullFloatRoute", FullFloatRoute, sizeof(FullFloatRoute), FullFloatRouteSha256, PixelExpectation::Cursor, {} },
					{ "CursorFamilyOnly", CursorFamilyOnly, sizeof(CursorFamilyOnly), CursorFamilyOnlySha256, PixelExpectation::Cursor, {} },
					{ "CursorWithLaser", CursorWithLaser, sizeof(CursorWithLaser), CursorWithLaserSha256, PixelExpectation::Cursor, {} },
					{ "FullWithoutLaser", FullWithoutLaser, sizeof(FullWithoutLaser), FullWithoutLaserSha256, PixelExpectation::Cursor, {} },
					{ "CursorWithOperators", CursorWithOperators, sizeof(CursorWithOperators), CursorWithOperatorsSha256, PixelExpectation::Cursor, {} },
					{ "FullWithoutOperators", FullWithoutOperators, sizeof(FullWithoutOperators), FullWithoutOperatorsSha256, PixelExpectation::Cursor, {} },
					{ "CursorWithHistory", CursorWithHistory, sizeof(CursorWithHistory), CursorWithHistorySha256, PixelExpectation::Cursor, {} },
					{ "FullWithoutHistory", FullWithoutHistory, sizeof(FullWithoutHistory), FullWithoutHistorySha256, PixelExpectation::Cursor, {} },
					{ "CursorWithTrustedSnapshot", CursorWithTrustedSnapshot, sizeof(CursorWithTrustedSnapshot), CursorWithTrustedSnapshotSha256, PixelExpectation::Cursor, {} },
					{ "FullWithoutTrustedSnapshot", FullWithoutTrustedSnapshot, sizeof(FullWithoutTrustedSnapshot), FullWithoutTrustedSnapshotSha256, PixelExpectation::Cursor, {} },
					{ "CursorWithShape", CursorWithShape, sizeof(CursorWithShape), CursorWithShapeSha256, PixelExpectation::Cursor, {} },
					{ "FullWithoutShape", FullWithoutShape, sizeof(FullWithoutShape), FullWithoutShapeSha256, PixelExpectation::Cursor, {} },
					{ "CursorWithDefaultInk", CursorWithDefaultInk, sizeof(CursorWithDefaultInk), CursorWithDefaultInkSha256, PixelExpectation::Cursor, {} },
					{ "FullWithoutDefaultInk", FullWithoutDefaultInk, sizeof(FullWithoutDefaultInk), FullWithoutDefaultInkSha256, PixelExpectation::Cursor, {} },
				};
				for (auto& item : matrixShaders)
					createSequenceShader(item.name, item.bytes, item.byteCount, item.hash, item.shader);
				std::fprintf(stderr, "[Draw3PixelTest] matrix_plan=69 old_cases=18 guarded_plan=18 total_cases=105 resource_groups=(s0,cb1-3,2d,array) query_timeout_ms=3000 driver=%s\n", driverName);
				for (UINT index = 0; index < 4; ++index)
					for (UINT mask : { 0u, 15u })
					{
						char name[128] = {};
						std::snprintf(name, sizeof(name), "matrix.route.%s.mask%02u", matrixShaders[index].name, mask);
						matrixProbe(name, matrixShaders[index].shader.Get(), matrixShaders[index].expectation, mask);
					}
				for (UINT mask = 0; mask < 16; ++mask)
				{
					char name[128] = {};
					std::snprintf(name, sizeof(name), "matrix.bind.original.mask%02u", mask);
					matrixProbe(name, originalPixelShader.Get(), PixelExpectation::Cursor, mask);
					// 每个资源组合后都恢复实际原始绑定再测原对象，避免把暖机当绑定因果。
					std::snprintf(name, sizeof(name), "matrix.restore.original.after_mask%02u", mask);
					matrixProbe(name, originalPixelShader.Get(), PixelExpectation::Cursor, 0);
				}
				matrixProbe("matrix.bind.original.finite_laser.mask15", originalPixelShader.Get(), PixelExpectation::Cursor, 15, true);
				for (UINT index = 4; index < ARRAYSIZE(matrixShaders); ++index)
					for (UINT mask : { 0u, 15u })
					{
						char name[128] = {};
						std::snprintf(name, sizeof(name), "matrix.family.%s.mask%02u", matrixShaders[index].name, mask);
						matrixProbe(name, matrixShaders[index].shader.Get(), matrixShaders[index].expectation, mask);
					}
				matrixProbe("matrix.final.original", originalPixelShader.Get(), PixelExpectation::Cursor, 0);
				matrixProbe("matrix.final.cursor_only", cursorShader.Get(), PixelExpectation::Cursor, 0);

				// 完整数学候选单独验收；原版失效只令像素对照 unavailable，不能伪造 equal。
				ComPtr<ID3D11PixelShader> guardedShader;
				std::fprintf(stderr, "[Draw3PixelTest] guarded_shader_sha256=%s bytes=%zu plan=18 comparison_tolerance=1\n",
					Draw3Win7GuardedShader::Sha256, sizeof(Draw3Win7GuardedShader::Bytecode));
				logResult("CreateGuardedCompletePS", device->CreatePixelShader(Draw3Win7GuardedShader::Bytecode,
					sizeof(Draw3Win7GuardedShader::Bytecode), nullptr, guardedShader.GetAddressOf()));

				const auto savedCursorAppearance = visual.appearance;
				visual.appearance.red = 1.0f;
				visual.appearance.green = visual.appearance.blue = 0.0f;
				visual.appearance.opacity = 1.0f;
				visual.appearance.fillAlpha = 0.5f;
				visual.appearance.outlineWidth = 1.25f;
				visual.appearance.outerOutlineWidth = 1.0f;
				visual.appearance.outlineOpacity = 1.0f;
				visual.appearance.outlineRed = visual.appearance.outlineGreen = visual.appearance.outlineBlue = 0.96f;
				const auto checkHighlightPixels = [&](const char* name, const std::vector<unsigned char>& pixels)
				{
					if (pixels.size() != size * size * 4) { ++failures; return; }
					const auto at = [&](UINT x, UINT y) { return pixels.data() + (y * size + x) * 4; };
					const auto* outer = at(48, 64);
					const auto* light = at(49, 64);
					const auto* fill = at(64, 64);
					const bool passed = outer[0] == 0 && outer[1] == 0 && outer[2] == 0 && outer[3] >= 250 &&
						std::abs(static_cast<int>(light[0]) - 245) <= 2 &&
						std::abs(static_cast<int>(light[1]) - 245) <= 2 &&
						std::abs(static_cast<int>(light[2]) - 245) <= 2 && light[3] == 255 &&
						fill[0] == 0 && fill[1] == 0 && std::abs(static_cast<int>(fill[2]) - 128) <= 1 &&
						std::abs(static_cast<int>(fill[3]) - 128) <= 1;
					std::fprintf(stderr, "[Draw3PixelTest] case=%s outer_bgra=(%u,%u,%u,%u) light_bgra=(%u,%u,%u,%u) fill_bgra=(%u,%u,%u,%u) result=%s\n",
						name, outer[0], outer[1], outer[2], outer[3], light[0], light[1], light[2], light[3],
						fill[0], fill[1], fill[2], fill[3], passed ? "PASS" : "FAIL");
					if (!passed) ++failures;
				};
				std::vector<unsigned char> highlightProduction, highlightGuarded;
				drawProbe("offscreen.cursor.highlight.production", offscreen.Get(), offscreenRtv.Get(), false,
					nullptr, PixelExpectation::Capture, true, &highlightProduction);
				checkHighlightPixels("offscreen.cursor.highlight.production.pixels", highlightProduction);
				drawProbe("offscreen.cursor.highlight.guarded", offscreen.Get(), offscreenRtv.Get(), false,
					guardedShader.Get(), PixelExpectation::Capture, true, &highlightGuarded);
				checkHighlightPixels("offscreen.cursor.highlight.guarded.pixels", highlightGuarded);
				visual.appearance = savedCursorAppearance;
				const auto originalStrokeBlend = renderer.strokeOperatorBlendState;
				enum class GuardedScenario { Cursor, CursorNoBlend, CursorRetain, Round, Thin, Varying, Highlighter, EraseRetain, DrawRetain };
				struct GuardedCase { const char* name; GuardedScenario kind; };
				const GuardedCase guardedPlan[] = {
					{ "cursor.production", GuardedScenario::Cursor },
					{ "cursor.blend_disabled", GuardedScenario::CursorNoBlend },
					{ "cursor.retain", GuardedScenario::CursorRetain },
					{ "ink.round", GuardedScenario::Round },
					{ "ink.thin", GuardedScenario::Thin },
					{ "ink.varying_radius", GuardedScenario::Varying },
					{ "ink.highlighter", GuardedScenario::Highlighter },
					{ "ink.erase_retain", GuardedScenario::EraseRetain },
					{ "ink.draw_retain", GuardedScenario::DrawRetain }
				};
				const auto nonzeroDestination = [](GuardedScenario kind)
				{
					return kind == GuardedScenario::CursorRetain || kind == GuardedScenario::EraseRetain || kind == GuardedScenario::DrawRetain;
				};
				const unsigned destinationBgra[] = { 192, 128, 64, 255 };
				const float opaqueDestination[] = { 64.0f / 255.0f, 128.0f / 255.0f, 192.0f / 255.0f, 1.0f };
				const float transparentDestination[] = { 0, 0, 0, 0 };
				const auto guardedDraw = [&](const char* name, ID3D11Texture2D* texture, ID3D11RenderTargetView* rtv,
					const GuardedCase& item, ID3D11PixelShader* shader, std::vector<unsigned char>& pixels)
				{
					if (!texture || !rtv || !shader || (item.kind == GuardedScenario::CursorNoBlend && !noBlend)) return false;
					renderer.backBufferTexture = texture;
					renderer.backBufferRTV = rtv;
					renderer.pixelShader = shader;
					renderer.SetScreenSize(size, size);
					renderer.operatorResolveBlendState = item.kind == GuardedScenario::CursorNoBlend ? noBlend : originalBlend;
					// 同一正式 VS/primitive 上传：此分界直接 resolve Add + Retain * 已知底图，补足原全零底图盲区。
					renderer.strokeOperatorBlendState = originalBlend;
					context->ClearRenderTargetView(rtv, nonzeroDestination(item.kind) ? opaqueDestination : transparentDestination);
					renderer.SetOMTarget(rtv);
					int drawResult = 0;
					if (item.kind == GuardedScenario::Cursor || item.kind == GuardedScenario::CursorNoBlend || item.kind == GuardedScenario::CursorRetain)
						renderer.DrawTransientDrawingCursor(visual);
					else if (item.kind == GuardedScenario::Highlighter)
					{
						const HighlighterPrimitive primitive = { {40.0f, 64.5f}, {88.0f, 64.5f}, {1.25f, 25.0f} };
						drawResult = renderer.DrawHighlighterPrimitives(std::span(&primitive, 1), {1.0f, 0.25f, 0.125f, 0.5f});
					}
					else
					{
						const float firstRadius = item.kind == GuardedScenario::Thin || item.kind == GuardedScenario::Varying ? 0.35f : 4.0f;
						const float lastRadius = item.kind == GuardedScenario::Varying ? 3.0f : firstRadius;
						const InkPoint points[] = { {40.0f, 64.5f, firstRadius, 0.0f}, {88.0f, 64.5f, lastRadius, 0.0f} };
						drawResult = renderer.DrawStroke(points, {1.0f, 0.25f, 0.125f, 0.5f}, StrokeShape::RoundCapsule,
							item.kind == GuardedScenario::EraseRetain ? InkOperatorKind::Erase : InkOperatorKind::Draw);
					}
					ComPtr<ID3D11BlendState> actualBlend;
					float blendFactor[4] = {};
					UINT sampleMask = 0;
					context->OMGetBlendState(actualBlend.GetAddressOf(), blendFactor, &sampleMask);
					const bool bindingMatched = actualBlend.Get() == (item.kind == GuardedScenario::CursorNoBlend ? noBlend.Get() : originalBlend.Get()) && sampleMask == 0xFFFFFFFF;
					const bool readable = readPixels(name, texture, rtv, PixelExpectation::Capture, false, &pixels);
					std::fprintf(stderr, "[Draw3PixelTest] case=%s draw_hr=%d resolve_blend=%p actual_blend=%p binding_status=%s destination=%s\n",
						name, drawResult, static_cast<void*>(originalBlend.Get()), static_cast<void*>(actualBlend.Get()),
						bindingMatched ? "PASS" : "FAIL", nonzeroDestination(item.kind) ? "opaque-known" : "transparent");
					renderer.backBufferTexture = originalTexture;
					renderer.backBufferRTV = originalRtv;
					renderer.pixelShader = originalPixelShader;
					renderer.operatorResolveBlendState = originalBlend;
					renderer.strokeOperatorBlendState = originalStrokeBlend;
					return readable && drawResult == 0 && bindingMatched;
				};
				const auto checkGuardedPixels = [&](const char* name, const GuardedCase& item, const std::vector<unsigned char>& pixels)
				{
					if (pixels.size() != size * size * 4) return false;
					const auto* center = pixels.data() + (size / 2 * size + size / 2) * 4;
					const bool opaque = nonzeroDestination(item.kind);
					unsigned changed = 0, fractional = 0, formulaErrors = 0, cornerErrors = 0;
					for (size_t offset = 0; offset < pixels.size(); offset += 4)
					{
						const auto* pixel = pixels.data() + offset;
						bool differs = false;
						for (unsigned channel = 0; channel < 4; ++channel)
							differs |= pixel[channel] != (opaque ? destinationBgra[channel] : 0);
						changed += differs;
						fractional += pixel[3] > 0 && pixel[3] < (opaque ? 255 : 120);
						const bool cursor = item.kind == GuardedScenario::Cursor || item.kind == GuardedScenario::CursorNoBlend || item.kind == GuardedScenario::CursorRetain;
						if (cursor)
						{
							// 原光标有灰色描边：不能把整图误当纯白；逐像素核圆形线性 AA、描边/填充及 Retain 公式。
							const size_t index = offset / 4;
							const float localX = static_cast<float>(index % size) + 0.5f - visual.x;
							const float localY = static_cast<float>(index / size) + 0.5f - visual.y;
							const float distance = std::sqrt(localX * localX + localY * localY) - visual.appearance.width * 0.5f;
							const float outer = std::clamp(0.5f - distance, 0.0f, 1.0f);
							const float inner = std::clamp(0.5f - distance - visual.appearance.outlineWidth, 0.0f, 1.0f);
							const float outlineAlpha = (outer - inner) * visual.appearance.opacity;
							const float fillAlpha = inner * visual.appearance.fillAlpha * visual.appearance.opacity;
							const float alpha = outlineAlpha + fillAlpha;
							const float outlineBgr[] = {visual.appearance.outlineBlue, visual.appearance.outlineGreen, visual.appearance.outlineRed};
							const float fillBgr[] = {visual.appearance.blue, visual.appearance.green, visual.appearance.red};
							for (unsigned channel = 0; channel < 4; ++channel)
							{
								const float add = channel == 3 ? alpha : outlineAlpha * outlineBgr[channel] + fillAlpha * fillBgr[channel];
								const float expected = add * 255.0f + (opaque ? (1.0f - alpha) * destinationBgra[channel] : 0.0f);
								formulaErrors += std::abs(pixel[channel] - expected) > 1.01f;
							}
						}
						else if (!opaque)
						{
							const float ratios[] = { 0.125f, 0.25f, 1.0f };
							for (unsigned channel = 0; channel < 3; ++channel)
								formulaErrors += std::abs(pixel[channel] - pixel[3] * ratios[channel]) > 1.01f;
						}
						else if (item.kind == GuardedScenario::EraseRetain)
							for (unsigned channel = 0; channel < 3; ++channel)
								formulaErrors += std::abs(pixel[channel] - pixel[3] * destinationBgra[channel] / 255.0f) > 1.01f;
					}
					for (unsigned index : {0u, size - 1, (size - 1) * size, size * size - 1})
						for (unsigned channel = 0; channel < 4; ++channel)
							cornerErrors += pixels[index * 4 + channel] != (opaque ? destinationBgra[channel] : 0);
					unsigned expectedCenter[] = {16, 32, 128, 128};
					if (item.kind == GuardedScenario::Cursor || item.kind == GuardedScenario::CursorNoBlend)
						for (auto& channel : expectedCenter) channel = 128;
					if (item.kind == GuardedScenario::CursorRetain)
					{
						expectedCenter[0] = 224; expectedCenter[1] = 192; expectedCenter[2] = 160; expectedCenter[3] = 255;
					}
					if (item.kind == GuardedScenario::DrawRetain)
					{
						expectedCenter[0] = 112; expectedCenter[1] = 96; expectedCenter[2] = 160; expectedCenter[3] = 255;
					}
					if (item.kind == GuardedScenario::EraseRetain)
						for (auto& channel : expectedCenter) channel = 0;
					bool centerValid = true;
					if (item.kind == GuardedScenario::Thin)
						centerValid = center[3] >= 20 && center[3] <= 110;
					else
						for (unsigned channel = 0; channel < 4; ++channel)
							centerValid &= std::abs(static_cast<int>(center[channel]) - static_cast<int>(expectedCenter[channel])) <= 1;
					const unsigned leftAlpha = pixels[(64 * size + 42) * 4 + 3];
					const unsigned rightAlpha = pixels[(64 * size + 85) * 4 + 3];
					const bool varyingValid = item.kind != GuardedScenario::Varying || (leftAlpha > 0 && leftAlpha < 120 && rightAlpha >= 120);
					const bool coverageValid = changed > (item.kind == GuardedScenario::Thin ? 40u : 100u);
					const bool aaValid = (item.kind != GuardedScenario::Thin && item.kind != GuardedScenario::EraseRetain) || fractional > 0;
					const bool passed = centerValid && varyingValid && coverageValid && aaValid && formulaErrors == 0 && cornerErrors == 0;
					std::fprintf(stderr, "[Draw3PixelTest] case=%s correctness=%s changed_pixels=%u fractional_alpha=%u premult_formula_errors=%u corner_errors=%u center=(%u,%u,%u,%u) varying_alpha=(%u,%u)\n",
						name, passed ? "PASS" : "FAIL", changed, fractional, formulaErrors, cornerErrors, center[0], center[1], center[2], center[3], leftAlpha, rightAlpha);
					return passed;
				};
				for (bool useBackBuffer : { true, false })
					for (const auto& item : guardedPlan)
					{
						++guardedCases;
						char name[128] = {}, referenceName[128] = {};
						std::snprintf(name, sizeof(name), "guarded.%s.%s", useBackBuffer ? "backbuffer" : "offscreen", item.name);
						std::snprintf(referenceName, sizeof(referenceName), "reference.%s.%s", useBackBuffer ? "backbuffer" : "offscreen", item.name);
						auto* texture = useBackBuffer ? backBuffer.Get() : offscreen.Get();
						auto* rtv = useBackBuffer ? backRtv.Get() : offscreenRtv.Get();
						std::vector<unsigned char> reference, candidate;
						const bool referenceReadable = guardedDraw(referenceName, texture, rtv, item, originalPixelShader.Get(), reference);
						const bool referenceValid = referenceReadable && checkGuardedPixels(referenceName, item, reference);
						const bool candidateReadable = guardedDraw(name, texture, rtv, item, guardedShader.Get(), candidate);
						const bool candidateValid = candidateReadable && checkGuardedPixels(name, item, candidate);
						unsigned mismatchPixels = 0, maxDelta = 0;
						if (referenceValid && candidateReadable)
							for (size_t offset = 0; offset < candidate.size(); offset += 4)
							{
								bool mismatched = false;
								for (unsigned channel = 0; channel < 4; ++channel)
								{
									const unsigned delta = static_cast<unsigned>(std::abs(static_cast<int>(reference[offset + channel]) - static_cast<int>(candidate[offset + channel])));
									maxDelta = (std::max)(maxDelta, delta);
									mismatched |= delta > 1;
								}
								mismatchPixels += mismatched;
							}
						if (!referenceValid) ++referenceUnavailable;
						const bool compared = referenceValid && candidateReadable;
						const bool passed = candidateValid && (!referenceValid || mismatchPixels == 0);
						if (!passed) ++guardedFailures;
						std::fprintf(stderr, "[Draw3PixelTest] case=%s result=%s reference_status=%s comparison=%s mismatch_pixels=%u max_channel_delta=%u reference_readable=%u candidate_readable=%u\n",
							name, !candidateReadable ? "ERROR" : passed ? "PASS" : "FAIL", referenceValid ? "available" : "unavailable",
							!referenceValid ? "unavailable" : compared && mismatchPixels == 0 ? "PASS" : "FAIL", mismatchPixels, maxDelta, referenceReadable, candidateReadable);
					}


			}
			std::fprintf(stderr, "[Draw3PixelTest] diagnostic_cases=%u diagnostic_failures=%u result=%s\n",
				diagnosticCases, diagnosticFailures, diagnosticCases == 7 && diagnosticFailures == 0 ? "PASS" : "FAIL");
			std::fprintf(stderr, "[Draw3PixelTest] sequence_cases=%u sequence_failures=%u result=%s\n",
				sequenceCases, sequenceFailures, sequenceCases == 5 && sequenceFailures == 0 ? "PASS" : "FAIL");
			std::fprintf(stderr, "[Draw3PixelTest] matrix_cases=%u matrix_failures=%u result=%s driver=%s\n",
				matrixCases, matrixFailures, matrixCases == 69 && matrixFailures == 0 ? "PASS" : "FAIL", driverName);
			std::fprintf(stderr, "[Draw3PixelTest] guarded_cases=%u guarded_failures=%u reference_unavailable=%u result=%s driver=%s\n",
				guardedCases, guardedFailures, referenceUnavailable,
				guardedCases == 18 && guardedFailures == 0 ? "PASS" : "FAIL", driverName);
			const HRESULT removed = device->GetDeviceRemovedReason();
			logResult("GetDeviceRemovedReason", removed);
			if (FAILED(removed)) ++failures;
			std::fprintf(stderr, "[Draw3PixelTest] production_cases=%u failures=%d result=%s\n",
				productionCases, failures, failures == 0 && productionCases == 5 ? "PASS" : "FAIL");
			return failures == 0 && productionCases == 5 && guardedCases == 18 && guardedFailures == 0 ? 0 : 1;
		}
		catch (...)
		{
			Report("FAIL", "renderer pixel probe exception");
			return 1;
		}
	}

	int RunRendererPixelTest() noexcept
	{
		return RunRendererPixelTestForDriver(D3D_DRIVER_TYPE_WARP);
	}

	int RunRendererHardwarePixelTest() noexcept
	{
		return RunRendererPixelTestForDriver(D3D_DRIVER_TYPE_HARDWARE);
	}

	int RunRendererMapCompatibilityTest() noexcept
	{
		int failures = 0;
		Microsoft::WRL::ComPtr<ID3D11Device> device;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
		D3D_FEATURE_LEVEL actualLevel = D3D_FEATURE_LEVEL_11_0;
		constexpr D3D_FEATURE_LEVEL requestedLevel[] = { D3D_FEATURE_LEVEL_11_0 };
		const HRESULT createResult = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP,
			nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, requestedLevel, ARRAYSIZE(requestedLevel),
			D3D11_SDK_VERSION, device.GetAddressOf(), &actualLevel, context.GetAddressOf());
		if (!Check(SUCCEEDED(createResult) && device && context &&
			actualLevel == D3D_FEATURE_LEVEL_11_0,
			"WARP FL11.0 device without HWND", failures)) return 1;

		InkRenderer renderer;
		renderer.device = device;
		renderer.context = context;
		renderer.viewportWidth = 64.0f;
		renderer.viewportHeight = 64.0f;
		D3D11_BUFFER_DESC constantDescription = {
			48, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER,
			D3D11_CPU_ACCESS_WRITE, 0, 0
		};
		if (!Check(SUCCEEDED(device->CreateBuffer(&constantDescription, nullptr,
			renderer.globalCB.GetAddressOf())), "create production constant buffer", failures))
			return 1;
		D3D11_BUFFER_DESC inkDescription = {};
		inkDescription.ByteWidth = static_cast<UINT>(
			InkRenderer::kMaxBufferCapacity * sizeof(InkPoint));
		inkDescription.Usage = D3D11_USAGE_DYNAMIC;
		inkDescription.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		inkDescription.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		inkDescription.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		inkDescription.StructureByteStride = sizeof(InkPoint);
		if (!Check(SUCCEEDED(device->CreateBuffer(&inkDescription, nullptr,
			renderer.inkDataBuffer.GetAddressOf())), "create production dynamic SRV buffer", failures))
			return 1;
		D3D11_SHADER_RESOURCE_VIEW_DESC viewDescription = {};
		viewDescription.Format = DXGI_FORMAT_UNKNOWN;
		viewDescription.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		viewDescription.Buffer.NumElements = static_cast<UINT>(InkRenderer::kMaxBufferCapacity);
		if (!Check(SUCCEEDED(device->CreateShaderResourceView(renderer.inkDataBuffer.Get(),
			&viewDescription, renderer.inkDataSRV.GetAddressOf())),
			"create production dynamic SRV", failures)) return 1;
		D3D11_BUFFER_DESC stagingDescription = inkDescription;
		stagingDescription.Usage = D3D11_USAGE_STAGING;
		stagingDescription.BindFlags = 0;
		stagingDescription.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		stagingDescription.MiscFlags = 0;
		stagingDescription.StructureByteStride = 0;
		Microsoft::WRL::ComPtr<ID3D11Buffer> staging;
		if (!Check(SUCCEEDED(device->CreateBuffer(&stagingDescription, nullptr,
			staging.GetAddressOf())), "create no-window readback buffer", failures)) return 1;

		const auto checkUploaded = [&](const void* expected, size_t bytes, const char* name)
		{
			context->CopyResource(staging.Get(), renderer.inkDataBuffer.Get());
			D3D11_MAPPED_SUBRESOURCE mapped = {};
			if (!Check(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)),
				"read back dynamic SRV upload", failures)) return false;
			const bool matches = std::memcmp(mapped.pData, expected, bytes) == 0;
			context->Unmap(staging.Get(), 0);
			return Check(matches, name, failures);
		};
		const DirectX::XMFLOAT4 color(0.2f, 0.4f, 0.6f, 1.0f);
		const std::array<InkPoint, 2> firstStroke = { InkPoint{ 2, 3, 4, 0 },
			InkPoint{ 18, 20, 4, 1 } };
		const std::array<InkPoint, 2> secondStroke = { InkPoint{ 5, 7, 3, 2 },
			InkPoint{ 30, 31, 3, 3 } };
		const std::array<ShapePrimitive, 1> shape = { ShapePrimitive{
			{ 4, 6, 2, 0 }, { 28, 32, 0, 0 } } };
		// 强制模拟 Win7/驱动不支持扩展：每批必须 DISCARD 并从零偏移上传。
		renderer.mapNoOverwriteOnDynamicBufferSRV = false;
		Check(renderer.DrawStroke(firstStroke, color) == 0 && renderer.m_bufferHead == 2,
			"first unsupported-SRV stroke uses DISCARD", failures);
		Check(renderer.DrawStroke(secondStroke, color) == 0 && renderer.m_bufferHead == 2,
			"second unsupported-SRV stroke resets offset", failures);
		checkUploaded(secondStroke.data(), sizeof(secondStroke),
			"second stroke occupies first two InkPoint slots");
		Check(renderer.DrawShapePrimitives(shape, ShapePrimitiveKind::SolidLine, color) == 0 &&
			renderer.m_bufferHead == 2, "unsupported-SRV shape resets offset", failures);
		checkUploaded(shape.data(), sizeof(shape), "shape occupies first two InkPoint slots");

		D3D11_FEATURE_DATA_D3D11_OPTIONS options = {};
		const bool warpOptionsAvailable = SUCCEEDED(device->CheckFeatureSupport(
			D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof(options)));
		std::fprintf(stderr, "[Draw3RendererMap] WARP_FL11_0 options=%d dynamic_srv_no_overwrite=%d\n",
			warpOptionsAvailable, warpOptionsAvailable && options.MapNoOverwriteOnDynamicBufferSRV != FALSE);
		Microsoft::WRL::ComPtr<ID3D11Device> hardwareDevice;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext> hardwareContext;
		D3D_FEATURE_LEVEL hardwareLevel = D3D_FEATURE_LEVEL_11_0;
		const HRESULT hardwareResult = D3D11CreateDevice(nullptr,
			D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
			requestedLevel, ARRAYSIZE(requestedLevel), D3D11_SDK_VERSION,
			hardwareDevice.GetAddressOf(), &hardwareLevel, hardwareContext.GetAddressOf());
		D3D11_FEATURE_DATA_D3D11_OPTIONS hardwareOptions = {};
		const bool hardwareOptionsAvailable = SUCCEEDED(hardwareResult) && hardwareDevice &&
			SUCCEEDED(hardwareDevice->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS,
				&hardwareOptions, sizeof(hardwareOptions)));
		std::fprintf(stderr,
			"[Draw3RendererMap] HARDWARE_FL11_0 create_hr=0x%08X options=%d dynamic_srv_no_overwrite=%d\n",
			static_cast<unsigned int>(hardwareResult), hardwareOptionsAvailable,
			hardwareOptionsAvailable && hardwareOptions.MapNoOverwriteOnDynamicBufferSRV != FALSE);
		if (warpOptionsAvailable && options.MapNoOverwriteOnDynamicBufferSRV)
		{
			D3D11_MAPPED_SUBRESOURCE mapped = {};
			if (Check(SUCCEEDED(context->Map(renderer.inkDataBuffer.Get(), 0,
				D3D11_MAP_WRITE_DISCARD, 0, &mapped)),
				"begin supported-SRV ring allocation", failures))
			{
				context->Unmap(renderer.inkDataBuffer.Get(), 0);
				renderer.m_bufferHead = 0;
				renderer.mapNoOverwriteOnDynamicBufferSRV = true;
				Check(renderer.DrawStroke(firstStroke, color) == 0 &&
					renderer.DrawStroke(secondStroke, color) == 0 &&
					renderer.m_bufferHead == 4,
					"supported-SRV device retains NO_OVERWRITE ring", failures);
			}
		}
		context->ClearState();
		renderer.ReleaseResources();
		if (failures == 0) Report("PASS", "no-window WARP dynamic-SRV map compatibility");
		return failures == 0 ? 0 : 1;
	}

	int RunRendererFailureCommitTest() noexcept
	{
		int failures = 0;
		Microsoft::WRL::ComPtr<ID3D11Device> device;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
		D3D_FEATURE_LEVEL actualLevel = D3D_FEATURE_LEVEL_11_0;
		constexpr D3D_FEATURE_LEVEL requestedLevel[] = { D3D_FEATURE_LEVEL_11_0 };
		const HRESULT createResult = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP,
			nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, requestedLevel, ARRAYSIZE(requestedLevel),
			D3D11_SDK_VERSION, device.GetAddressOf(), &actualLevel, context.GetAddressOf());
		if (!Check(SUCCEEDED(createResult) && device && context &&
			actualLevel == D3D_FEATURE_LEVEL_11_0,
			"failure test creates no-window WARP FL11.0 device", failures)) return 1;

		InkRenderer renderer;
		renderer.device = device;
		renderer.context = context;
		renderer.viewportWidth = 64.0f;
		renderer.viewportHeight = 64.0f;
		renderer.mapNoOverwriteOnDynamicBufferSRV = false;
		const D3D11_BUFFER_DESC constantDescription = {
			48, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER,
			D3D11_CPU_ACCESS_WRITE, 0, 0
		};
		if (!Check(SUCCEEDED(device->CreateBuffer(&constantDescription, nullptr,
			renderer.globalCB.GetAddressOf())), "failure test creates constant buffer", failures))
			return 1;

		const auto createBufferPair = [&](UINT byteWidth,
			Microsoft::WRL::ComPtr<ID3D11Buffer>& writable,
			Microsoft::WRL::ComPtr<ID3D11Buffer>& unwritable) -> bool
		{
			D3D11_BUFFER_DESC description = {};
			description.ByteWidth = byteWidth;
			description.Usage = D3D11_USAGE_DYNAMIC;
			description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			description.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			description.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
			description.StructureByteStride = byteWidth /
				static_cast<UINT>(InkRenderer::kMaxBufferCapacity);
			if (FAILED(device->CreateBuffer(&description, nullptr,
				writable.GetAddressOf()))) return false;
			// 合法的 DEFAULT 缓冲区没有 CPU 写权限；真实 Map 应返回失败 HRESULT。
			description.Usage = D3D11_USAGE_DEFAULT;
			description.CPUAccessFlags = 0;
			return SUCCEEDED(device->CreateBuffer(&description, nullptr,
				unwritable.GetAddressOf()));
		};
		Microsoft::WRL::ComPtr<ID3D11Buffer> writableInk;
		Microsoft::WRL::ComPtr<ID3D11Buffer> unwritableInk;
		Microsoft::WRL::ComPtr<ID3D11Buffer> writableHighlighter;
		Microsoft::WRL::ComPtr<ID3D11Buffer> unwritableHighlighter;
		if (!Check(createBufferPair(static_cast<UINT>(
			InkRenderer::kMaxBufferCapacity * sizeof(InkPoint)),
			writableInk, unwritableInk) &&
			createBufferPair(static_cast<UINT>(
			InkRenderer::kMaxBufferCapacity * sizeof(HighlighterPrimitive)),
			writableHighlighter, unwritableHighlighter),
			"failure test creates valid writable/unwritable structured buffers", failures))
			return 1;

		const DirectX::XMFLOAT4 color(0.2f, 0.4f, 0.6f, 1.0f);
		const std::vector<InkPoint> points = {
			{ 4.0f, 4.0f, 3.0f, 0.0f },
			{ 12.0f, 12.0f, 3.0f, 1.0f },
			{ 20.0f, 20.0f, 3.0f, 2.0f }
		};
		ActiveStroke pen(6.0f, 500.0f);
		pen.realPoints = points;
		renderer.inkDataBuffer = unwritableInk;
		const LiveRasterSubmission failedPen = CommitStablePrefixToL1(pen, 0.0, 0.0, color,
			StrokeShape::RoundCapsule, renderer, 64, 64);
		Check(!failedPen.succeeded && IsRectEmpty(&failedPen.dirty) &&
			pen.committedIndex == 0 &&
			!pen.hasCommittedGeometry,
			"failed real pen Map leaves stable L1 cursor unchanged", failures);
		renderer.inkDataBuffer = writableInk;
		const LiveRasterSubmission retriedPen = CommitStablePrefixToL1(pen, 0.0, 0.0, color,
			StrokeShape::RoundCapsule, renderer, 64, 64);
		Check(retriedPen.succeeded && !IsRectEmpty(&retriedPen.dirty) &&
			pen.committedIndex == 1 &&
			pen.hasCommittedGeometry,
			"pen stable L1 retries once after writable buffer restored", failures);

		ActiveStroke highlighter(6.0f, 500.0f,
			StrokeWidthMode::SimulatedPressure, true);
		highlighter.realPoints = points;
		renderer.highlighterPrimitiveBuffer = unwritableHighlighter;
		const LiveRasterSubmission failedHighlighter = CommitStablePrefixToL1(highlighter,
			0.0, 0.0, color, StrokeShape::RoundCapsule, renderer, 64, 64);
		Check(!failedHighlighter.succeeded && IsRectEmpty(&failedHighlighter.dirty) &&
			highlighter.committedIndex == 0 &&
			!highlighter.hasCommittedGeometry &&
			highlighter.committedHighlighterGeometry.primitives.empty(),
			"failed real highlighter Map does not cache unsubmitted geometry", failures);
		renderer.highlighterPrimitiveBuffer = writableHighlighter;
		const LiveRasterSubmission retriedHighlighter = CommitStablePrefixToL1(highlighter,
			0.0, 0.0, color, StrokeShape::RoundCapsule, renderer, 64, 64);
		Check(retriedHighlighter.succeeded &&
			!IsRectEmpty(&retriedHighlighter.dirty) && highlighter.committedIndex == 1 &&
			highlighter.hasCommittedGeometry &&
			highlighter.committedHighlighterGeometry.primitives.size() == 1,
			"highlighter L1 retry caches stable prefix exactly once", failures);

		ActiveStroke eraser(6.0f, 500.0f);
		eraser.realPoints = { points[0], points[1] };
		renderer.inkDataBuffer = unwritableInk;
		const LiveRasterSubmission failedEraser = CommitEraserRealPointsToL1(eraser,
			StrokeShape::RoundCapsule, renderer, 64, 64);
		Check(!failedEraser.succeeded && IsRectEmpty(&failedEraser.dirty) &&
			eraser.committedIndex == 0 &&
			!eraser.hasCommittedGeometry,
			"failed real eraser Map leaves L1 cursor unchanged", failures);
		renderer.inkDataBuffer = writableInk;
		const LiveRasterSubmission retriedEraser = CommitEraserRealPointsToL1(eraser,
			StrokeShape::RoundCapsule, renderer, 64, 64);
		Check(retriedEraser.succeeded && !IsRectEmpty(&retriedEraser.dirty) &&
			eraser.committedIndex == 1 &&
			eraser.hasCommittedGeometry,
			"eraser L1 retry commits accepted real points once", failures);

		ActiveStroke eraserDot(6.0f, 500.0f);
		eraserDot.hasInputStartPoint = true;
		eraserDot.inputStartPoint = points[0];
		renderer.inkDataBuffer = unwritableInk;
		const LiveRasterSubmission failedDot = CommitEraserRealPointsToL1(eraserDot,
			StrokeShape::RoundCapsule, renderer, 64, 64);
		Check(!failedDot.succeeded && IsRectEmpty(&failedDot.dirty) &&
			!eraserDot.hasCommittedGeometry,
			"failed eraser single-point Map preserves retry eligibility", failures);
		renderer.inkDataBuffer = writableInk;
		const LiveRasterSubmission retriedDot = CommitEraserRealPointsToL1(eraserDot,
			StrokeShape::RoundCapsule, renderer, 64, 64);
		Check(retriedDot.succeeded && !IsRectEmpty(&retriedDot.dirty) &&
			eraserDot.hasCommittedGeometry,
			"single-point eraser retry commits after buffer restored", failures);

		// 先建立可信前缀，再令追加批次的真实 Map 失败；已有指纹和游标应保留，但不能再用于抬笔。
		const auto checkFailedAppend = [&](ActiveStroke& stroke, const InkPoint& next,
			const auto& submit, const char* name)
		{
			// 这两笔的首批提交发生在上面的用例里，当时 L1 已有别的内容，按规则不算可信前缀。
			// 这里只验证“追加失败会让可信前缀失效”，所以先把它置为可信并对齐当前 L1 世代。
			stroke.l1PrefixExact = true;
			stroke.l1PrefixEpoch = renderer.StableLayerEpoch();
			const bool wasExact = stroke.l1PrefixExact;
			const auto hash = stroke.l1PrefixHash;
			const auto count = stroke.l1PrefixPointCount;
			const auto index = stroke.committedIndex;
			stroke.realPoints.push_back(next);
			renderer.inkDataBuffer = unwritableInk;
			const auto failed = submit();
			renderer.inkDataBuffer = writableInk;
			Check(wasExact && !failed.succeeded && IsRectEmpty(&failed.dirty) &&
				!stroke.l1PrefixExact && !stroke.l1WriteRegionKnown && stroke.l1PrefixHash == hash &&
				stroke.l1PrefixPointCount == count && stroke.committedIndex == index, name, failures);
		};
		checkFailedAppend(pen, { 28.0f, 28.0f, 3.0f, 3.0f }, [&]
		{
			return CommitStablePrefixToL1(pen, 0.0, 0.0, color, StrokeShape::RoundCapsule, renderer, 64, 64);
		}, "failed pen append invalidates L1 prefix exactness");
		checkFailedAppend(eraser, points.back(), [&]
		{
			return CommitEraserRealPointsToL1(eraser, StrokeShape::RoundCapsule, renderer, 64, 64);
		}, "failed eraser append invalidates L1 prefix exactness");

		pen.l0DrawPoints = points;
		renderer.inkDataBuffer = unwritableInk;
		Check(!DrawL0LiveComposite(pen, color, StrokeShape::RoundCapsule,
			renderer, false), "L0 pen reports real Map failure", failures);
		renderer.inkDataBuffer = writableInk;
		Check(DrawL0LiveComposite(pen, color, StrokeShape::RoundCapsule,
			renderer, false), "L0 pen reports retry submission", failures);
		renderer.highlighterPrimitiveBuffer = unwritableHighlighter;
		Check(!DrawL0LiveComposite(highlighter, color, StrokeShape::RoundCapsule,
			renderer, false), "L0 highlighter reports real Map failure", failures);
		renderer.highlighterPrimitiveBuffer = writableHighlighter;
		Check(DrawL0LiveComposite(highlighter, color, StrokeShape::RoundCapsule,
			renderer, false), "L0 highlighter reports retry submission", failures);
		const std::array<ShapePrimitive, 1> shape = { ShapePrimitive{
			{ 4, 6, 2, 0 }, { 28, 32, 0, 0 } } };
		renderer.inkDataBuffer = unwritableInk;
		Check(renderer.DrawShapePrimitives(shape, ShapePrimitiveKind::SolidLine, color) < 0,
			"Shape batch reports real Map failure", failures);
		renderer.inkDataBuffer = writableInk;
		Check(renderer.DrawShapePrimitives(shape, ShapePrimitiveKind::SolidLine, color) == 0,
			"Shape batch reports retry submission", failures);

		context->ClearState();
		renderer.ReleaseResources();

		// 故障用例只创建了上传缓冲区。复用 WARP 设备，初始化完整的离屏 shader 与操作层供读回。
		int width = 128, height = 64;
		if (!Check(renderer.Init(device.Get(), context.Get(), nullptr, width, height, D3D_DRIVER_TYPE_WARP, true),
			"write bounds test initializes offscreen production renderer", failures)) return 1;
		auto& l1 = renderer.layerL1;
		auto& l0 = renderer.layerL0;
		renderer.ClearOperatorLayer(l1);
		renderer.ClearOperatorLayer(l0);
		const RECT whole = { 0, 0, width, height }, leftColumn = { 0, 0, 1, height };
		const auto readPlane = [&](ID3D11Texture2D* source, RECT region) -> std::vector<unsigned char>
		{
			D3D11_TEXTURE2D_DESC description = {};
			source->GetDesc(&description);
			const size_t stride = description.Format == DXGI_FORMAT_R16_FLOAT ? 2 : 4;
			if (IsRectEmpty(&region)) return {};
			const size_t rowBytes = (region.right - region.left) * stride;
			description.Usage = D3D11_USAGE_STAGING;
			description.BindFlags = description.MiscFlags = 0;
			description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
			if (!Check(SUCCEEDED(device->CreateTexture2D(&description, nullptr, staging.GetAddressOf())),
				"write bounds staging texture", failures)) return {};
			context->OMSetRenderTargets(0, nullptr, nullptr);
			context->CopyResource(staging.Get(), source);
			std::vector<unsigned char> pixels((region.bottom - region.top) * rowBytes);
			D3D11_MAPPED_SUBRESOURCE mapped = {};
			if (!Check(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)),
				"write bounds pixel readback", failures)) return {};
			for (LONG y = region.top; y < region.bottom; ++y)
			{
				const auto* row = static_cast<const unsigned char*>(mapped.pData) + y * mapped.RowPitch;
				std::memcpy(pixels.data() + (y - region.top) * rowBytes, row + region.left * stride, rowBytes);
			}
			context->Unmap(staging.Get(), 0);
			return pixels;
		};
		const auto planePixels = [&](ID3D11Texture2D* source, RECT region, bool identity, const char* name)
		{
			const auto pixels = readPlane(source, region);
			D3D11_TEXTURE2D_DESC description = {};
			source->GetDesc(&description);
			const bool retain = description.Format == DXGI_FORMAT_R16_FLOAT;
			const unsigned char clearAdd[4] = {};
			const unsigned char clearRetain[2] = { 0, 0x3C }; // R16F 1.0
			const auto* clearPixel = retain ? clearRetain : clearAdd;
			const size_t stride = retain ? sizeof(clearRetain) : sizeof(clearAdd);
			bool allIdentity = true;
			for (size_t offset = 0; offset < pixels.size(); offset += stride)
				if (std::memcmp(pixels.data() + offset, clearPixel, stride) != 0) allIdentity = false;
			Check(!pixels.empty() && allIdentity == identity, name, failures);
		};
		const auto clearAndRead = [&](const OperatorLayerResources& layer, const char* name)
		{
			const auto before = renderer.OperatorCounters();
			renderer.ClearOperatorLayerContent(layer);
			const auto& after = renderer.OperatorCounters();
			Check(after.partialClears == before.partialClears + 1 &&
				after.fullClears == before.fullClears && after.skippedClears == before.skippedClears &&
				renderer.OperatorLayerEmpty(layer), name, failures);
			planePixels(layer.addTexture.Get(), whole, true, "declared clear restores all Add pixels");
			planePixels(layer.retainTexture.Get(), whole, true, "declared clear restores all Retain pixels");
			// 即使某条断言失败，也让下一用例从空层开始。
			renderer.ClearOperatorLayer(layer);
		};

		// 单点右边界 -83+80+3=0，裁剪为空；右伸 max(0.25, 80×0.05)=4 后，
		// 胶囊实体右边界为 1，覆盖第 0 列。写域外扩后至多 6×64=384，小于 128×64/16=512。
		const InkPoint edgeDot = { -83.0f, 24.5f, 80.0f, 0.0f };
		ActiveStroke edgeEraser(160.0f, 500.0f);
		edgeEraser.eraserShape = EraserShape::Circle;
		edgeEraser.realPoints = { edgeDot };
		const RECT oldBounds = RectFromStrokePoints(edgeEraser.realPoints, width, height);
		Check(IsRectEmpty(&oldBounds), "unextended edge dot has empty clipped bounds", failures);
		const auto edgeCircle = CommitEraserRealPointsToL1(edgeEraser, StrokeShape::RoundCapsule, renderer, width, height);
		Check(edgeCircle.succeeded && IsRectEmpty(&edgeCircle.dirty) && renderer.OperatorLayerEmpty(l1),
			"provisional edge circle does not declare an artificial extension", failures);
		planePixels(l1.retainTexture.Get(), leftColumn, true, "provisional edge circle leaves column zero untouched");

		ActiveStroke edgeFallback(160.0f, 500.0f);
		edgeFallback.hasInputStartPoint = true;
		edgeFallback.inputStartPoint = edgeDot;
		const auto edgeErase = CommitEraserRealPointsToL1(edgeFallback, StrokeShape::RoundCapsule, renderer, width, height);
		Check(edgeErase.succeeded && !renderer.OperatorLayerEmpty(l1),
			"round eraser fallback edge dot records L1 content", failures);
		planePixels(l1.retainTexture.Get(), leftColumn, false, "round eraser edge dot changes L1 Retain in column zero");
		clearAndRead(l1, "declared L1 eraser edge dot clears once without full fallback");

		ActiveStroke stablePen(6.0f, 500.0f);
		stablePen.realPoints = points;
		const auto stable = CommitStablePrefixToL1(stablePen, 0.0, 0.0, color,
			StrokeShape::RoundCapsule, renderer, width, height);
		Check(stable.succeeded && stablePen.committedIndex == 1 && !renderer.OperatorLayerEmpty(l1),
			"two-point stable pen prefix records L1 content", failures);
		planePixels(l1.addTexture.Get(), whole, false, "stable pen prefix changes L1 Add");
		clearAndRead(l1, "declared L1 stable pen prefix clears once without full fallback");

		ActiveStroke livePen(160.0f, 500.0f);
		livePen.l0DrawPoints = { edgeDot };
		livePen.currentL0Rect = oldBounds;
		Check(DrawL0LiveComposite(livePen, color, StrokeShape::RoundCapsule, renderer, false) &&
			!renderer.OperatorLayerEmpty(l0), "pen edge dot records L0 content", failures);
		planePixels(l0.addTexture.Get(), leftColumn, false, "pen edge dot changes L0 Add in column zero");
		clearAndRead(l0, "declared L0 edge dot clears once without full fallback");

		// 两种合成及 L1 隔离检查均从同一张非均匀不透明 BGRA 底图开始，回读整张 L2。
		UINT rowBytes = 0;
		std::vector<unsigned char> background;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> l2Readback;
		const auto prepareL2Readback = [&]
		{
			rowBytes = width * 4;
			background.resize(rowBytes * height);
			for (int y = 0; y < height; ++y)
			{
				for (int x = 0; x < width; ++x)
				{
					auto* pixel = background.data() + y * rowBytes + x * 4;
					pixel[0] = static_cast<unsigned char>(32 + (x * 7 + y * 3) % 192);
					pixel[1] = static_cast<unsigned char>(32 + (x * 3 + y * 5) % 192);
					pixel[2] = static_cast<unsigned char>(32 + (x * 5 + y * 7) % 192);
					pixel[3] = 255;
				}
			}
			D3D11_TEXTURE2D_DESC description = {};
			renderer.layerL2Texture->GetDesc(&description);
			description.Usage = D3D11_USAGE_STAGING;
			description.BindFlags = description.MiscFlags = 0;
			description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			return Check(SUCCEEDED(device->CreateTexture2D(&description, nullptr,
				l2Readback.ReleaseAndGetAddressOf())), "pen-up L2 staging texture", failures);
		};
		if (!prepareL2Readback()) return 1;

		const auto resetLayers = [&]
		{
			renderer.SetScreenSize(width, height);
			renderer.ClearOperatorLayer(l1);
			renderer.ClearOperatorLayer(l0);
		};
		const auto fillL2 = [&]
		{
			context->OMSetRenderTargets(0, nullptr, nullptr);
			renderer.NormalizeL2();
			context->UpdateSubresource(renderer.layerL2Texture.Get(), 0, nullptr, background.data(), rowBytes, 0);
		};
		const auto readL2 = [&]
		{
			context->OMSetRenderTargets(0, nullptr, nullptr);
			if (!renderer.NormalizeL2()) return std::vector<unsigned char>{};
			context->CopyResource(l2Readback.Get(), renderer.layerL2Texture.Get());
			std::vector<unsigned char> pixels(background.size());
			D3D11_MAPPED_SUBRESOURCE mapped = {};
			if (!Check(SUCCEEDED(context->Map(l2Readback.Get(), 0, D3D11_MAP_READ, 0, &mapped)),
				"pen-up whole L2 readback", failures)) return std::vector<unsigned char>{};
			for (int y = 0; y < height; ++y)
			{
				const auto* source = static_cast<const unsigned char*>(mapped.pData) + y * mapped.RowPitch;
				std::memcpy(pixels.data() + y * rowBytes, source, rowBytes);
			}
			context->Unmap(l2Readback.Get(), 0);
			return pixels;
		};
		const auto resolveL2 = [&](RECT dirty, const OperatorLayerResources* singleLayer)
		{
			fillL2();
			auto* target = renderer.layerL2RTV.Get();
			const bool resolved = singleLayer
				? renderer.ApplyOperatorLayer(target, *singleLayer, dirty)
				: renderer.ApplyOperatorLayers(target, l1, l0, dirty);
			if (!Check(resolved, "pen-up operator resolve", failures))
				return std::vector<unsigned char>{};
			return readL2();
		};
		const auto checkPixels = [&](const std::vector<unsigned char>& reference,
			const std::vector<unsigned char>& actual, const char* name)
		{
			Check(!reference.empty() && reference != background && actual == reference, name, failures);
		};

		constexpr uint32_t rgb = 0x3377BB;
		constexpr float byteToFloat = 1.0f / 255.0f;
		const StoredInkStyle penStyle{ StoredInkType::Pen, rgb, 1.0f };
		const StoredInkStyle translucentStyle{ StoredInkType::Pen, rgb, 0.35f };
		const StoredInkStyle markerStyle{ StoredInkType::Highlighter, rgb, 0.42f };
		const DirectX::XMFLOAT4 penColor(0x33 * byteToFloat, 0x77 * byteToFloat,
			0xBB * byteToFloat, translucentStyle.opacity);
		const DirectX::XMFLOAT4 markerColor(penColor.x, penColor.y, penColor.z, markerStyle.opacity);
		const StoredInkStyle circleStyle{ StoredInkType::Eraser, 0, 1.0f };
		StoredInkStyle rectangleStyle = circleStyle;
		rectangleStyle.eraserShape = EraserShape::Rectangle;
		std::vector<InkPoint> replayPoints;
		HighlighterGeometry geometryScratch;
		const auto replay = [&](const InkStroke& stroke, const OperatorLayerResources& layer,
			float originX = 0.0f, float originY = 0.0f)
		{
			const auto result = DrawStoredStroke(stroke, renderer,
				{ &layer, originX, originY, width, height }, replayPoints, geometryScratch);
			Check(result.succeeded && !IsRectEmpty(&result.dirty) && !renderer.OperatorLayerEmpty(layer),
				"pen-up stored replay submits visible geometry and declares write bounds", failures);
			return result.dirty;
		};

		const auto footprintRegion = [&](std::span<const SignedTileCoordinate> undoTiles,
			float viewportX, float viewportY, const RECT& dirty)
		{
			const auto tiles = BuildStrokeScreenRegion(undoTiles, {viewportX, viewportY, 1.0f}, width, height);
			DirtyRegion region;
			for (const RECT& rect : tiles.Rects())
			{
				RECT clipped = {};
				if (IntersectRect(&clipped, &rect, &dirty)) region.Add(clipped);
			}
			region.Normalize(kCompositeDirtyCost);
			return region;
		};

		// 路径 B 的交叉笔画覆盖两条对角线，急折处和交点都含半透明重叠。
		const std::vector<StoredInkPoint> crossed = {
			{ 14, 16, 8 }, { 85, 47, 10 }, { 20, 49, 6 }, { 81, 15, 9 }, { 84, 29, 8 }
		};
		const InkStroke unrelated({ StoredInkType::Pen, 0xF5A620, 1.0f },
			{ { 24, 37, 5 }, { 112, 32, 5 } });
		struct PathBCase
		{
			const char* name;
			InkStroke stroke;
		};
		const std::array pathBCases = {
			PathBCase{ "path B opaque pen", InkStroke(penStyle, crossed) },
			PathBCase{ "path B translucent self-crossing pen", InkStroke(translucentStyle, crossed) },
			PathBCase{ "path B highlighter", InkStroke(markerStyle, crossed) },
			PathBCase{ "path B round eraser", InkStroke(circleStyle, crossed) },
			PathBCase{ "path B rectangular eraser", InkStroke(rectangleStyle, crossed) },
			PathBCase{ "path B legacy solid line",
				InkStroke({ StoredInkType::SolidLine, rgb, 0.8f }, { { 19, 15, 6 }, { 90, 42, 6 } }) },
			PathBCase{ "path B legacy outline rectangle",
				InkStroke({ StoredInkType::OutlineRectangle, rgb, 0.8f }, { { 19, 15, 6 }, { 90, 42, 6 } }) },
			PathBCase{ "path B single point", InkStroke(translucentStyle, { { 42, 30, 7 } }) },
			PathBCase{ "path B single-point round eraser", InkStroke(circleStyle, { { 42, 30, 56 } }) },
			PathBCase{ "path B large single point (8px extension)",
				InkStroke(penStyle, { { -162, 24.5f, 320 } }) }
		};
		for (const auto& test : pathBCases)
		{
			resetLayers();
			const RECT referenceDirty = replay(test.stroke, l1);
			const auto reference = resolveL2(referenceDirty, nullptr);

			resetLayers();
			replay(unrelated, l1);
			const auto unrelatedBefore = resolveL2(whole, &l1);
			replay(unrelated, l0); // 模拟有待清除的活动预览。
			renderer.ClearOperatorLayerContent(l0);
			const RECT dirty = replay(test.stroke, l0);
			const auto actual = resolveL2(dirty, &l0);
			renderer.ClearOperatorLayerContent(l0);
			checkPixels(reference, actual, test.name);
			Check(renderer.OperatorLayerEmpty(l0), "path B L0 is tracked empty after commit", failures);
			planePixels(l0.addTexture.Get(), whole, true, "path B whole L0 Add is zero");
			planePixels(l0.retainTexture.Get(), whole, true, "path B whole L0 Retain is one");
			Check(!renderer.OperatorLayerEmpty(l1), "path B L1 still tracks other stroke", failures);
			checkPixels(unrelatedBefore, resolveL2(whole, &l1), "path B preserves unrelated L1 stroke");
		}

		// 画布左侧外的大半径单点：入库重放的可见性裁剪与历史瓦片足迹都不含单点的右伸量（既有行为，
		// 抬笔后右伸进画布的细条不进入 L2，已记为既有问题）。这里只要求重放成功且工作区不留残余。
		resetLayers();
		const InkStroke clippedDot(penStyle, { { edgeDot.x, edgeDot.y, edgeDot.r * 2.0f } });
		const auto clippedDotResult = DrawStoredStroke(clippedDot, renderer,
			{ &l0, 0.0f, 0.0f, width, height }, replayPoints, geometryScratch);
		Check(clippedDotResult.succeeded, "path B clipped stored dot replay succeeds", failures);
		renderer.ClearOperatorLayerContent(l0);
		planePixels(l0.addTexture.Get(), whole, true, "path B clipped dot leaves no L0 Add residue");
		planePixels(l0.retainTexture.Get(), whole, true, "path B clipped dot leaves no L0 Retain residue");

		// 采样间隔约 8ms，保护窗长 4.5 个间隔，使三批各保留 5 个未提交点。
		std::vector<InkPoint> real;
		for (int index = 0; index < 68; ++index)
		{
			const int phase = index % 32;
			const int rise = phase <= 16 ? phase : 32 - phase;
			real.push_back({ 12.0f + index * 1.375f, 22.0f + rise * 0.875f,
				2.5f + (index % 5) * 0.25f, index / 128.0f });
		}
		constexpr std::array<size_t, 3> batchSizes{ 24, 45, 68 };
		const auto commitPrefix = [&](ActiveStroke& stroke, std::span<const InkPoint> source,
			size_t count, DirectX::XMFLOAT4 inkColor)
		{
			stroke.realPoints.assign(source.begin(), source.begin() + count);
			const auto batch = CommitStablePrefixToL1(stroke, 4.0 / 128.0, 0.5 / 128.0, inkColor,
				StrokeShape::RoundCapsule, renderer, width, height);
			Check(batch.succeeded && !IsRectEmpty(&batch.dirty) && stroke.hasCommittedGeometry &&
				stroke.committedIndex == count - 6, "path A stable batch reaches expected boundary", failures);
		};
		const auto drawTail = [&](const ActiveStroke& stroke, const StoredInkStyle& style,
			std::span<const InkPoint> finalPoints, float tailOriginX = 0.0f, float tailOriginY = 0.0f,
			bool regionalOk = false)
		{
			renderer.ClearOperatorLayer(l0);
			return DrawCompletedStrokeTail(stroke, style, finalPoints, renderer, l0,
				tailOriginX, tailOriginY, width, height, geometryScratch, regionalOk);
		};
		const auto rejectTail = [&](const ActiveStroke& stroke, const StoredInkStyle& style,
			std::span<const InkPoint> finalPoints, const char* name)
		{
			const auto result = drawTail(stroke, style, finalPoints);
			Check(!result.eligible && renderer.OperatorLayerEmpty(l0), name, failures);
		};
		const auto checkFingerprint = [&](const ActiveStroke& stroke, const char* name)
		{
			const auto prefix = std::span<const InkPoint>(stroke.realPoints).first(stroke.committedIndex + 1);
			Check(stroke.l1PrefixPointCount == prefix.size() &&
				stroke.l1PrefixHash == HashL1PrefixPoints(prefix), name, failures);
		};

		resetLayers();
		ActiveStroke completedPen(6.0f, 500.0f);
		for (size_t count : batchSizes)
		{
			commitPrefix(completedPen, real, count, penColor);
			checkFingerprint(completedPen, "path A cumulative prefix fingerprint matches whole prefix");
		}
		const size_t boundary = batchSizes.back() - 6;
		auto finalPen = real;
		for (size_t index = boundary + 1; index < finalPen.size(); ++index)
			finalPen[index].r = 3.0f - static_cast<float>(index - boundary) * 0.5f;
		finalPen.back().y += 1.5f;
		auto changed = finalPen;
		changed[boundary / 2].x += 0.5f;
		rejectTail(completedPen, translucentStyle, changed, "path A rejects modified interior position");
		changed = finalPen;
		changed[boundary].x += 0.5f;
		rejectTail(completedPen, translucentStyle, changed, "path A rejects modified boundary position");
		changed = finalPen;
		changed[boundary].r += 0.25f;
		rejectTail(completedPen, translucentStyle, changed, "path A rejects modified boundary radius");

		const auto penTail = drawTail(completedPen, translucentStyle, finalPen);
		Check(penTail.eligible && penTail.succeeded && !renderer.OperatorLayerEmpty(l0),
			"path A pen rasterizes only its completed tail into L0", failures);
		const auto splitPen = resolveL2(penTail.dirty, nullptr);
		const auto livePenOnly = resolveL2(whole, &l0);
		resetLayers();
		renderer.MarkStableLayerForeignWrite();
		renderer.SetOperatorTarget(l1, whole);
		Check(renderer.DrawStrokeOrDot(std::span<const InkPoint>(finalPen).subspan(boundary),
			penColor, StrokeShape::RoundCapsule) >= 0, "path A tail-only reference raster", failures);
		checkPixels(resolveL2(whole, &l1), livePenOnly, "path A L0 contains exactly the completed pen tail");
		resetLayers();
		renderer.MarkStableLayerForeignWrite();
		renderer.SetOperatorTarget(l1, whole);
		Check(renderer.DrawStrokeOrDot(finalPen, penColor, StrokeShape::RoundCapsule) >= 0,
			"path A whole pen reference raster", failures);
		checkPixels(resolveL2(whole, &l1), splitPen, "path A finished pen equals whole raster");

		resetLayers();
		ActiveStroke mismatched(6.0f, 500.0f);
		commitPrefix(mismatched, real, batchSizes[0], penColor);
		auto corrected = real;
		corrected[batchSizes[0] - 6].x += 0.5f;
		commitPrefix(mismatched, corrected, batchSizes[1], penColor);
		// 恢复末点后指纹相同，仍须因上一批接续失配拒绝复用已经绘制的像素。
		mismatched.realPoints = real;
		checkFingerprint(mismatched, "path A restored junction matches fingerprint");
		Check(!mismatched.l1PrefixExact, "path A failed junction marks prefix inexact", failures);
		rejectTail(mismatched, translucentStyle, real, "path A rejects edited junction between batches");

		const std::vector<InkPoint> eraserPath = {
			{ 17, 17, 4, 0 }, { 23, 20, 6, 1 }, { 33, 26, 7, 2 },
			{ 33, 37, 5, 3 }, { 50, 39, 8, 4 }, { 61, 26, 6, 5 }
		};
		for (const auto& style : { circleStyle, rectangleStyle })
		{
			const bool round = style.eraserShape == EraserShape::Circle;
			resetLayers();
			ActiveStroke sweep(12.0f, 500.0f);
			sweep.eraserShape = style.eraserShape;
			for (size_t count : { 2u, 4u, 6u })
			{
				sweep.realPoints.assign(eraserPath.begin(), eraserPath.begin() + count);
				const auto batch = CommitEraserRealPointsToL1(sweep,
					StrokeShape::RoundCapsule, renderer, width, height);
				Check(batch.succeeded && !IsRectEmpty(&batch.dirty) && sweep.committedIndex == count - 1,
					"path A eraser batch submits new sweep segments", failures);
			}
			const auto tail = drawTail(sweep, style, sweep.realPoints);
			Check(tail.eligible && tail.succeeded && renderer.OperatorLayerEmpty(l0),
				"path A fully committed eraser leaves L0 empty", failures);
			const auto splitEraser = resolveL2(tail.dirty, &l1);
			planePixels(l0.addTexture.Get(), whole, true, "path A eraser leaves L0 Add untouched");
			planePixels(l0.retainTexture.Get(), whole, true, "path A eraser leaves L0 Retain untouched");
			std::vector<InkPoint> completed;
			const auto stored = FinalizeStoredStroke(sweep, style, 0.0, completed);
			if (Check(stored.has_value(), "path A builds whole eraser reference", failures))
			{
				resetLayers();
				replay(*stored, l1);
				checkPixels(resolveL2(whole, &l1), splitEraser, round
					? "path A round eraser equals whole raster" : "path A rectangular eraser equals whole raster");
			}
		}

		const auto checkFirstEraserPoint = [&](const StoredInkStyle& style, std::span<const InkPoint> path,
			bool ownsStableLayer, bool expectTail, const char* name)
		{
			resetLayers();
			const bool round = style.eraserShape == EraserShape::Circle;
			ActiveStroke dotFirst(12.0f, 500.0f);
			dotFirst.eraserShape = style.eraserShape;
			dotFirst.realPoints = { path.front() };
			const auto dot = CommitEraserRealPointsToL1(dotFirst,
				StrokeShape::RoundCapsule, renderer, width, height);
			Check(dot.succeeded && !IsRectEmpty(&dot.dirty) && dotFirst.hasCommittedGeometry &&
				dotFirst.l1PrefixExact == round, "path A eraser submits and classifies its first mark", failures);
			checkFingerprint(dotFirst, "path A first mark hashes exactly one point");
			rejectTail(dotFirst, style, dotFirst.realPoints, round
				? "path A rejects round eraser after one point" : "path A rejects rectangular eraser after one point");

			const RECT otherBounds{ 106, 40, 124, 60 };
			if (!ownsStableLayer)
			{
				ActiveStroke other(4.0f, 500.0f);
				other.realPoints = { { 111, 50, 2, 0 }, { 119, 50, 2, 1 }, { 121, 50, 2, 2 } };
				const auto otherPrefix = CommitStablePrefixToL1(other, 0.0, 0.0, color,
					StrokeShape::RoundCapsule, renderer, width, height);
				Check(otherPrefix.succeeded && !IsRectEmpty(&otherPrefix.dirty),
					"shared L1 contains separate contact ink", failures);
			}
			dotFirst.realPoints.assign(path.begin(), path.end());
			const auto appended = CommitEraserRealPointsToL1(dotFirst,
				StrokeShape::RoundCapsule, renderer, width, height, ownsStableLayer);
			Check(appended.succeeded && dotFirst.committedIndex == path.size() - 1 &&
				dotFirst.l1PrefixExact == expectTail, "path A eraser appends and classifies its first segment", failures);
			checkFingerprint(dotFirst, "path A first segment completes the eraser prefix fingerprint");
			if (!expectTail)
			{
				rejectTail(dotFirst, style, dotFirst.realPoints, name);
				if (!ownsStableLayer)
					planePixels(l1.addTexture.Get(), otherBounds, false, "shared L1 keeps the other contact's ink");
				return;
			}

			const auto tail = drawTail(dotFirst, style, dotFirst.realPoints);
			if (!Check(tail.eligible && tail.succeeded && renderer.OperatorLayerEmpty(l0), name, failures)) return;
			const auto actual = resolveL2(tail.dirty, nullptr);
			std::vector<InkPoint> completed;
			const auto stored = FinalizeStoredStroke(dotFirst, style, 0.0, completed);
			if (!Check(stored.has_value(), "path A builds whole circle-first eraser reference", failures)) return;
			resetLayers();
			replay(*stored, l0);
			const auto reference = resolveL2(whole, &l0);
			if (!Check(!reference.empty() && reference != background && actual.size() == reference.size(),
				"path A circle-first eraser has comparable L2 readbacks", failures)) return;
			size_t changedPixels = 0;
			int maxDelta = 0;
			bool interiorMatched = true;
			for (size_t pixel = 0; pixel < reference.size(); pixel += 4)
			{
				int pixelDelta = 0;
				for (size_t channel = 0; channel < 4; ++channel)
					pixelDelta = (std::max)(pixelDelta, std::abs(static_cast<int>(reference[pixel + channel]) - actual[pixel + channel]));
				changedPixels += pixelDelta != 0;
				maxDelta = (std::max)(maxDelta, pixelDelta);
				if (reference[pixel + 3] == 0) interiorMatched &= pixelDelta == 0;
			}
			std::fprintf(stderr, "[Draw3RendererCommitFailure] case=%s changed_pixels=%zu max_channel_delta=%d\n",
				name, changedPixels, maxDelta);
			if (maxDelta == 0) checkPixels(reference, actual, "path A circle-first eraser matches byte for byte");
			else Check(interiorMatched && maxDelta <= 1, "path A circle-first eraser differs by at most one AA level", failures);
		};
		const std::array shortFirst = { InkPoint{ 35, 30, 28, 0 }, InkPoint{ 37, 31, 28, 1 }, InkPoint{ 61, 29, 28, 2 } };
		const std::array sharpShrink = { InkPoint{ 35, 30, 28, 0 }, InkPoint{ 63, 31, 6, 1 }, InkPoint{ 85, 34, 8, 2 } };
		const std::array clippedFirst = { InkPoint{ 35, 30, 28, 0 }, InkPoint{ 37, 30, 6, 1 }, InkPoint{ 85, 34, 8, 2 } };
		checkFirstEraserPoint(circleStyle, eraserPath, true, true, "path A accepts round eraser after provisional circle");
		checkFirstEraserPoint(circleStyle, shortFirst, true, true, "path A accepts a first segment shorter than its radius");
		checkFirstEraserPoint(circleStyle, sharpShrink, true, true, "path A accepts a sharply shrinking first capsule");
		checkFirstEraserPoint(circleStyle, clippedFirst, true, false, "path A rejects first capsule that truncates the circle");
		checkFirstEraserPoint(circleStyle, eraserPath, false, false, "path A keeps a provisional circle in shared L1");
		checkFirstEraserPoint(rectangleStyle, eraserPath, true, false, "path A rejects initial rectangular eraser dot");

		resetLayers();
		ActiveStroke marker(6.0f, 500.0f, StrokeWidthMode::SimulatedPressure, true);
		for (size_t count : batchSizes) commitPrefix(marker, real, count, markerColor);
		const auto markerTail = drawTail(marker, markerStyle, real);
		Check(markerTail.eligible && markerTail.succeeded && !renderer.OperatorLayerEmpty(l0),
			"path A highlighter with matching primitive prefix draws its tail", failures);
		const auto splitMarker = resolveL2(markerTail.dirty, nullptr);
		resetLayers();
		const auto markerGeometry = BuildHighlighterGeometry(real);
		renderer.MarkStableLayerForeignWrite();
		renderer.SetOperatorTarget(l1, whole);
		Check(renderer.DrawHighlighterPrimitives(markerGeometry.primitives, markerColor) >= 0,
			"path A whole highlighter reference raster", failures);
		checkPixels(resolveL2(whole, &l1), splitMarker, "path A highlighter equals whole primitive raster");

		resetLayers();
		ActiveStroke duplicateMarker(6.0f, 500.0f, StrokeWidthMode::SimulatedPressure, true);
		auto duplicate = real;
		const size_t firstBoundary = batchSizes[0] - 6;
		// 整笔会跳过分界点，第二批独立生成却会从这个分界点开始扫掠。
		duplicate[firstBoundary].x = duplicate[firstBoundary - 1].x + 0.125f;
		duplicate[firstBoundary].y = duplicate[firstBoundary - 1].y;
		for (size_t count : batchSizes) commitPrefix(duplicateMarker, duplicate, count, markerColor);
		rejectTail(duplicateMarker, markerStyle, duplicate, "path A rejects highlighter dedup across batches");

		// 入库坐标 = 局部坐标 + 画布偏移，重放时再减回。往返不能逐点还原时，L1 里按局部坐标画的前缀
		// 与日后的整笔重放会有可见差异，路径 A 必须拒绝；能逐点还原时结果与整笔重放逐字节相同。
		constexpr float inexactOriginX = 1234.567f, inexactOriginY = -765.4321f;
		constexpr float exactOriginX = 1024.0f, exactOriginY = -512.0f;
		for (int exactCase = 0; exactCase < 2; ++exactCase)
		{
			resetLayers();
			ActiveStroke offsetPen(6.0f, 500.0f);
			auto localPoints = real;
			for (auto& point : localPoints)
			{
				if (exactCase)
				{
					// 坐标取 1/8 像素的整数倍：与 1024、-512 相加减在单精度内没有舍入。
					point.x = std::round(point.x * 8.0f) / 8.0f;
					point.y = std::round(point.y * 8.0f) / 8.0f;
				}
				else
				{
					point.x += 0.1f;
					point.y += 0.3f;
				}
			}
			for (size_t count : batchSizes) commitPrefix(offsetPen, localPoints, count, penColor);
			const float originX = exactCase ? exactOriginX : inexactOriginX;
			const float originY = exactCase ? exactOriginY : inexactOriginY;
			std::vector<InkPoint> offsetFinal;
			// 关闭拟合、收尖，保留定稿的公切线约束。
			const auto stored = FinalizeStoredStroke(offsetPen, translucentStyle, 0.0, offsetFinal, originX, originY);
			if (!Check(stored.has_value(), "path A finalizes pen with nonzero canvas origin", failures)) continue;
			const auto offsetTail = drawTail(offsetPen, translucentStyle, offsetFinal, originX, originY);
			if (!exactCase)
			{
				Check(!offsetTail.eligible && renderer.OperatorLayerEmpty(l0),
					"path A rejects a canvas origin that does not round-trip exactly", failures);
				continue;
			}
			Check(offsetTail.eligible && offsetTail.succeeded, "path A accepts an exactly round-tripping canvas origin", failures);
			const auto offsetActual = resolveL2(offsetTail.dirty, nullptr);
			resetLayers();
			replay(*stored, l1, originX, originY);
			checkPixels(resolveL2(whole, &l1), offsetActual, "path A equals stored replay under an exact canvas origin");
		}
		// 大画布让长对角线跨过足够多的瓦片，规整后仍保留多个矩形。
		width = height = 1280;
		if (!Check(renderer.Resize(nullptr, width, height), "stroke region resizes offscreen renderer", failures) ||
			!prepareL2Readback()) return 1;

		const RECT regionalWhole = { 0, 0, width, height };
		auto regionalPen = real;
		for (auto& point : regionalPen)
		{
			point.x = point.x * 0.375f + 4.0f;
			point.r = 2.5f;
		}
		auto survivorPen = regionalPen;
		for (auto& point : survivorPen) point.x += 330.0f;
		const std::array regionalEraser = {
			InkPoint{ 12, 21, 4, 0 }, InkPoint{ 20, 22, 6, 1 }, InkPoint{ 31, 26, 7, 2 },
			InkPoint{ 31, 37, 5, 3 }, InkPoint{ 45, 39, 8, 4 }, InkPoint{ 53, 31, 6, 5 }
		};
		const auto checkRegionalTail = [&](bool eraseFirst)
		{
			resetLayers();
			const auto epoch = renderer.StableLayerEpoch();
			Check(renderer.StableLayerContactOwned(), "full L1 clear restores contact ownership", failures);
			ActiveStroke first(6.0f, 500.0f), survivor(6.0f, 500.0f);
			const auto& firstStyle = eraseFirst ? circleStyle : translucentStyle;
			for (size_t index = 0; index < batchSizes.size(); ++index)
			{
				if (eraseFirst)
				{
					const size_t count = index + 2;
					first.realPoints.assign(regionalEraser.begin(), regionalEraser.begin() + count);
					const auto batch = CommitEraserRealPointsToL1(first,
						StrokeShape::RoundCapsule, renderer, width, height, false);
					Check(batch.succeeded && !IsRectEmpty(&batch.dirty) && first.committedIndex == count - 1,
						"regional round eraser commits each stable batch", failures);
				}
				else commitPrefix(first, regionalPen, batchSizes[index], penColor);
				commitPrefix(survivor, survivorPen, batchSizes[index], penColor);
			}
			if (!Check(renderer.StableLayerContactOwned() && renderer.StableLayerEpoch() == epoch &&
				renderer.CanClearOperatorLayerRegion(l1) && first.l1PrefixExact && !first.l1PrefixSharedStart &&
				survivor.l1PrefixExact && survivor.l1PrefixSharedStart &&
				first.l1WriteRegionKnown && !first.l1WriteRegion.Empty() &&
				survivor.l1WriteRegionKnown && !survivor.l1WriteRegion.Empty(),
				"interleaved bounded prefixes remain exact and contact-owned", failures)) return;

			if (eraseFirst) first.realPoints.assign(regionalEraser.begin(), regionalEraser.end());
			std::vector<InkPoint> firstFinal, survivorFinal;
			const auto firstStored = FinalizeStoredStroke(first, firstStyle, 0.0, firstFinal);
			const auto survivorStored = FinalizeStoredStroke(survivor, translucentStyle, 0.0, survivorFinal);
			if (!Check(firstStored.has_value() && survivorStored.has_value(),
				"regional contacts produce two stored strokes", failures)) return;
			// 橡皮定稿直接用真实点列，只有普通笔会写出处理过的尾段。
			const std::span<const InkPoint> firstPoints = eraseFirst
				? std::span<const InkPoint>(first.realPoints) : std::span<const InkPoint>(firstFinal);
			rejectTail(survivor, translucentStyle, survivorFinal, "shared-start tail requires regional permission");

			const RECT firstBounds = first.l1WriteRegion.Bounds();
			const RECT survivorBounds = survivor.l1WriteRegion.Bounds();
			if (!Check(firstBounds.right + 4 <= survivorBounds.left - 4,
				"regional fixture keeps the expanded contact prefixes apart", failures)) return;
			planePixels(eraseFirst ? l1.retainTexture.Get() : l1.addTexture.Get(), firstBounds, false,
				"ending contact has visible L1 prefix pixels before regional clear");
			planePixels(l1.addTexture.Get(), survivorBounds, false,
				"surviving contact has visible L1 prefix pixels before regional clear");
			const auto survivorAdd = readPlane(l1.addTexture.Get(), survivorBounds);
			const auto survivorRetain = readPlane(l1.retainTexture.Get(), survivorBounds);

			const auto resolveRegionalTail = [&](const ActiveStroke& stroke,
				const StoredInkStyle& style, std::span<const InkPoint> points, const InkStroke& stored)
			{
				const auto tail = drawTail(stroke, style, points, 0.0f, 0.0f, true);
				const auto footprint = BuildStrokeTileFootprint(stored);
				if (!Check(tail.eligible && tail.succeeded && !renderer.OperatorLayerEmpty(l0) &&
					footprint.has_value(), "regional stroke submits its tail and builds a footprint", failures))
					return DirtyRegion{};
				const auto region = footprintRegion(footprint->undoTiles, 0.0f, 0.0f, tail.dirty);
				if (!Check(!region.Empty() &&
					renderer.ApplyOperatorLayers(renderer.layerL2RTV.Get(), l1, l0, region.Rects()),
					"regional tail resolves L1 and L0 over its stroke footprint", failures)) return DirtyRegion{};
				return region;
			};

			fillL2();
			const auto firstRegion = resolveRegionalTail(first, firstStyle, firstPoints, *firstStored);
			if (firstRegion.Empty()) return;
			if (!Check(renderer.ClearOperatorLayerRegion(l1, first.l1WriteRegion.Rects()) &&
				renderer.StableLayerEpoch() == epoch && renderer.StableLayerContactOwned(),
				"regional clear keeps the L1 epoch and ownership", failures)) return;
			renderer.ClearOperatorLayerContent(l0);
			for (const RECT& rect : firstRegion.Rects())
			{
				planePixels(l1.addTexture.Get(), rect, true, "regional clear restores ending footprint Add");
				planePixels(l1.retainTexture.Get(), rect, true, "regional clear restores ending footprint Retain");
			}
			Check(!survivorAdd.empty() && !survivorRetain.empty() &&
				readPlane(l1.addTexture.Get(), survivorBounds) == survivorAdd &&
				readPlane(l1.retainTexture.Get(), survivorBounds) == survivorRetain,
				"regional clear preserves both survivor planes byte for byte", failures);
			if (resolveRegionalTail(survivor, translucentStyle, survivorFinal, *survivorStored).Empty()) return;
			const auto actual = readL2();

			if (!eraseFirst)
			{
				const std::array foreignPoints{ InkPoint{ 12, 8, 2, 0 }, InkPoint{ 40, 8, 2, 1 } };
				renderer.SetOperatorTarget(l1);
				Check(renderer.DrawStroke(foreignPoints, penColor) >= 0, "foreign write draws into L1", failures);
				const auto untrackedEpoch = renderer.StableLayerEpoch();
				Check(untrackedEpoch != epoch && !renderer.StableLayerContactOwned(),
					"bounds-free L1 bind loses contact ownership", failures);
				const auto rejected = drawTail(survivor, translucentStyle, survivorFinal, 0.0f, 0.0f, true);
				Check(!rejected.eligible && renderer.OperatorLayerEmpty(l0),
					"shared-start tail is rejected after a foreign L1 bind", failures);
				const auto untrackedAdd = readPlane(l1.addTexture.Get(), regionalWhole);
				const auto untrackedRetain = readPlane(l1.retainTexture.Get(), regionalWhole);
				const bool canClear = renderer.CanClearOperatorLayerRegion(l1);
				const bool cleared = renderer.ClearOperatorLayerRegion(l1, survivor.l1WriteRegion.Rects());
				Check(!untrackedAdd.empty() && !untrackedRetain.empty() && !canClear && !cleared &&
					renderer.StableLayerEpoch() == untrackedEpoch && !renderer.StableLayerContactOwned() &&
					readPlane(l1.addTexture.Get(), regionalWhole) == untrackedAdd &&
					readPlane(l1.retainTexture.Get(), regionalWhole) == untrackedRetain,
					"regional clear refuses untracked L1 without changing its state or pixels", failures);

				renderer.ClearOperatorLayerContent(l1);
				Check(renderer.StableLayerContactOwned() && renderer.OperatorLayerEmpty(l1),
					"tracked L1 clear restores ownership after a bounds-free bind", failures);
				const std::array<RECT, 1> smallWrite{ RECT{ 1, 1, 3, 3 } };
				renderer.NoteOperatorWrite(l1, smallWrite.front());
				const auto foreignEpoch = renderer.StableLayerEpoch();
				Check(!renderer.StableLayerContactOwned(), "explicit L1 write loses contact ownership", failures);
				Check(renderer.ClearOperatorLayerRegion(l1, smallWrite) && !renderer.OperatorLayerEmpty(l1) &&
					renderer.StableLayerEpoch() == foreignEpoch && !renderer.StableLayerContactOwned(),
					"regional clear preserves registered L1 bounds and foreign ownership state", failures);
				const auto clears = renderer.OperatorCounters().partialClears;
				renderer.ClearOperatorLayerContent(l1);
				Check(renderer.OperatorCounters().partialClears == clears + 1 &&
					renderer.StableLayerContactOwned() && renderer.OperatorLayerEmpty(l1),
					"partial tracking clear restores contact ownership", failures);
			}

			resetLayers();
			fillL2();
			// 参照逐笔完整重放并合成整张画布，覆盖区域候选遗漏像素的情况。
			replay(*firstStored, l0);
			Check(renderer.ApplyOperatorLayer(renderer.layerL2RTV.Get(), l0, regionalWhole),
				"regional reference resolves the first whole stroke", failures);
			renderer.ClearOperatorLayerContent(l0);
			replay(*survivorStored, l0);
			Check(renderer.ApplyOperatorLayer(renderer.layerL2RTV.Get(), l0, regionalWhole),
				"regional reference resolves the second whole stroke", failures);
			checkPixels(readL2(), actual, eraseFirst ? "regional eraser and pen equal whole stroke replay"
				: "regional two pens equal whole stroke replay");
		};
		checkRegionalTail(false);
		checkRegionalTail(true);

		struct StrokeRegionCase
		{
			const char* name;
			InkStroke stroke;
			bool longDiagonal;
			float viewportX = 0.0f;
			float viewportY = 0.0f;
		};
		const std::array strokeRegionCases = {
			StrokeRegionCase{ "thin pen diagonal",
				InkStroke(translucentStyle, { { 176, 176, 4 }, { 1104, 1104, 4 } }), true },
			// 斜线偏离瓦片对角线，让粗笔尖的扫掠跨进窄笔尖够不到的瓦片。
			StrokeRegionCase{ "diameter-120 highlighter diagonal",
				InkStroke(markerStyle, { { 176, 232, 120 }, { 1104, 1160, 120 } }), true },
			StrokeRegionCase{ "radius-150 round eraser diagonal",
				InkStroke(circleStyle, { { 176, 176, 300 }, { 1104, 1104, 300 } }), true },
			// 只有单点胶囊的右伸部分跨过 x=512 瓦片边界。
			StrokeRegionCase{ "radius-100 pen dot",
				InkStroke(translucentStyle, { { 408, 576.5f, 200 } }), false },
			StrokeRegionCase{ "partly off-canvas pen diagonal",
				InkStroke(translucentStyle, { { -140, 120, 8 }, { 818, 1080, 8 } }), true },
			StrokeRegionCase{ "pen diagonal under fractional viewport",
				InkStroke(translucentStyle, { { 176, 176, 6 }, { 1104, 1104, 6 } }), true, 17.375f, -12.0f }
		};
		for (const auto& test : strokeRegionCases)
		{
			const auto checkCase = [&](bool condition, const char* assertion)
			{
				const auto message = std::string(test.name) + " " + assertion;
				return Check(condition, message.c_str(), failures);
			};
			const auto footprint = BuildStrokeTileFootprint(test.stroke);
			if (!checkCase(footprint.has_value(), "builds a footprint")) continue;

			resetLayers();
			fillL2();
			const RECT referenceDirty = replay(test.stroke, l0, test.viewportX, test.viewportY);
			// 参照按整张画布合成：栅格脏区若漏掉实际画到的像素，两边就会不同。
			if (!checkCase(!IsRectEmpty(&referenceDirty) &&
				renderer.ApplyOperatorLayer(renderer.layerL2RTV.Get(), l0, RECT{ 0, 0, width, height }),
				"resolves the whole canvas")) continue;
			const auto reference = readL2();

			resetLayers();
			fillL2();
			const RECT candidateDirty = replay(test.stroke, l0, test.viewportX, test.viewportY);
			const auto region = footprintRegion(footprint->undoTiles,
				test.viewportX, test.viewportY, candidateDirty);
			const auto rects = region.Rects();
			checkCase(!region.Empty() && (!test.longDiagonal || rects.size() > 1),
				"retains the expected number of resolve rects");
			bool disjoint = true;
			for (size_t i = 0; i < rects.size(); ++i)
			{
				for (size_t j = i + 1; j < rects.size(); ++j)
				{
					RECT overlap = {};
					if (IntersectRect(&overlap, &rects[i], &rects[j])) disjoint = false;
				}
			}
			if (!checkCase(disjoint, "has disjoint resolve rects") ||
				!checkCase(renderer.ApplyOperatorLayer(renderer.layerL2RTV.Get(), l0, rects),
					"resolves its footprint region")) continue;
			checkPixels(reference, readL2(), test.name);
		}
		resetLayers();

		context->ClearState();
		renderer.ReleaseResources();
		if (failures == 0) Report("PASS", "no-window WARP raster submission failure retry");
		return failures == 0 ? 0 : 1;
	}

	int RunLaserRasterFailureTest() noexcept
	{
		int failures = 0;
		Microsoft::WRL::ComPtr<ID3D11Device> device;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
		D3D_FEATURE_LEVEL actualLevel = D3D_FEATURE_LEVEL_11_0;
		constexpr D3D_FEATURE_LEVEL requestedLevel[] = { D3D_FEATURE_LEVEL_11_0 };
		const HRESULT createResult = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP,
			nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, requestedLevel, ARRAYSIZE(requestedLevel),
			D3D11_SDK_VERSION, device.GetAddressOf(), &actualLevel, context.GetAddressOf());
		if (!Check(SUCCEEDED(createResult) && device && context &&
			actualLevel == D3D_FEATURE_LEVEL_11_0,
			"Laser test creates no-window WARP FL11.0 device", failures)) return 1;

		Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
		Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
		Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
		if (!Check(SUCCEEDED(device.As(&dxgiDevice)) && dxgiDevice &&
			SUCCEEDED(dxgiDevice->GetAdapter(adapter.GetAddressOf())) && adapter &&
			SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory2),
				reinterpret_cast<void**>(factory.GetAddressOf()))) && factory,
			"Laser test finds WARP DXGI 1.2 factory", failures)) return 1;
		DXGI_SWAP_CHAIN_DESC1 description = {};
		description.Width = 64;
		description.Height = 64;
		description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		description.SampleDesc.Count = 1;
		description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		description.BufferCount = 2;
		description.Scaling = DXGI_SCALING_STRETCH;
		description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
		description.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
		Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain;
		if (!Check(SUCCEEDED(factory->CreateSwapChainForComposition(device.Get(),
			&description, nullptr, swapChain.GetAddressOf())) && swapChain,
			"Laser test creates FLIP composition swapchain without HWND", failures)) return 1;

		InkRenderer renderer;
		// 独立 WARP fixture 保持默认兼容偏好；实际 WARP 不启用兆芯专用上传。
		if (!Check(renderer.Init(device.Get(), context.Get(), swapChain.Get(), 64, 64, D3D_DRIVER_TYPE_WARP, true),
			"Laser test initializes production renderer and shaders", failures))
		{
			context->ClearState();
			renderer.ReleaseResources();
			return 1;
		}
		if (!Check(renderer.EnsureLaserResources(64, 64),
			"Laser raster test selects its actual texture resources", failures)) return 1;
		D3D11_BUFFER_DESC unwritableDescription = {};
		renderer.inkDataBuffer->GetDesc(&unwritableDescription);
		// 合法的 DEFAULT 缓冲区没有 CPU 写权限，第二层真实 Map 必须失败。
		unwritableDescription.Usage = D3D11_USAGE_DEFAULT;
		unwritableDescription.CPUAccessFlags = 0;
		Microsoft::WRL::ComPtr<ID3D11Buffer> unwritableInk;
		if (Check(SUCCEEDED(device->CreateBuffer(&unwritableDescription, nullptr,
			unwritableInk.GetAddressOf())),
			"Laser test creates non-CPU-writable structured buffer", failures))
		{
			failures += RunLaserRasterFailureProductionProbe(renderer,
				unwritableInk.Get());
		}
		context->ClearState();
		renderer.ReleaseResources();
		if (failures == 0) Report("PASS", "no-window WARP Laser bake transaction");
		return failures == 0 ? 0 : 1;
	}

	int RunHiddenWindowRuntimeMetricsSmoke(const wchar_t* privateOutputRoot) noexcept
	{
		_CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
		_CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
		_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
		int failures = 0;
		try
		{
			if (!Check(privateOutputRoot && *privateOutputRoot && !ProductRunning(),
				"U3H00 private smoke starts without a product run", failures)) return 1;
			const std::filesystem::path root(privateOutputRoot);
			if (!Check(root.is_absolute() && root != root.root_path() &&
				root == root.lexically_normal() && root.native().size() < MAX_PATH - 64,
				"U3H00 bounded absolute private root", failures)) return 1;
			// caller 提供任务私有 root；逐组件拒 reparse，固定子目录必须是本轮全新创建。
			auto checked = root.root_path();
			const auto directorySafe = [](const std::filesystem::path& path)
			{
				const DWORD attributes = GetFileAttributesW(path.c_str());
				return attributes != INVALID_FILE_ATTRIBUTES &&
					(attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
					(attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
			};
			if (!Check(directorySafe(checked), "U3H00 non-reparse root anchor", failures)) return 1;
			for (const auto& component : root.relative_path())
			{
				checked /= component;
				if (!Check(directorySafe(checked), "U3H00 non-reparse private parent", failures)) return 1;
			}
			const auto output = root / L"u3-h-host-metrics";
			if (!Check(CreateDirectoryW(output.c_str(), nullptr) && directorySafe(output),
				"U3H00 create-new smoke directory", failures)) return 1;
			std::fprintf(stderr, "[Draw3HostMetrics] output=%ls\\n", output.c_str());
			const auto absent = [](const std::filesystem::path& path)
			{ return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND; };
			const auto neverStarted = output / L"unstarted.json";
			if (!Check(!ProductHost().WriteRuntimeMetrics(neverStarted.c_str()) && absent(neverStarted),
				"U3H01 never-started Host refuses export", failures)) return 1;

			Inkeys::Window::Service service(64);
			StyleContext style{ &service };
			struct StopBeforeWindowDestruction
			{
				Inkeys::Window::Service& service;
				~StopBeforeWindowDestruction() { StopProduct(); service.StopAndJoin(); }
			} stopGuard{ service }; // 声明在 style 后：异常/早退也先真 Stop，再销毁回调上下文和 HWND。
			const std::wstring suffix = std::to_wstring(GetCurrentProcessId()) + L".MetricsSmoke";
			std::vector<Inkeys::Window::WindowSpec> specs;
			specs.push_back(MakeHiddenSpec(Inkeys::Window::WindowRole::MagnifierHost,
				L"Inkeys.Draw3.Hidden.Magnifier." + suffix, DefWindowProcW, 320, 240));
			specs.push_back(MakeHiddenSpec(Inkeys::Window::WindowRole::Freeze,
				L"Inkeys.Draw3.Hidden.Freeze." + suffix, DefWindowProcW, 320, 240));
			specs.push_back(MakeHiddenSpec(Inkeys::Window::WindowRole::DrawpadPresentation,
				L"Inkeys.Draw3.Hidden.Presentation." + suffix, DefWindowProcW, 320, 240));
			specs.push_back(MakeHiddenSpec(Inkeys::Window::WindowRole::Drawpad,
				L"Inkeys.Draw3.Hidden.Drawpad." + suffix, DrawpadMsgCallback, 320, 240));
			if (!Check(service.Start(specs), "U3H02 create invisible legacy Window Service", failures)) return 1;
			const HWND drawpad = service.Handle(Inkeys::Window::WindowRole::Drawpad);
			const HWND presentation = service.Handle(Inkeys::Window::WindowRole::DrawpadPresentation);
			for (const auto& spec : specs)
			{
				DWORD process = 0;
				const HWND window = service.Handle(spec.role);
				if (!Check(window && GetWindowThreadProcessId(window, &process) &&
					process == GetCurrentProcessId() && !IsWindowVisible(window),
					"U3H02 HWND belongs to this invisible service", failures)) return 1;
			}
			const HostStyleCallbacks callbacks{ &style, &ApplyDrawpadStyle };
			HostStartOptions options{ HostPresentationMode::UlwDirtyRect };
			options.allowDirectComposition = false;
			if (!Check(StartProduct(drawpad, presentation, callbacks, options),
				"U3H03 defaultoff real Host starts", failures)) return 1;
			const auto off = ProductHost().RuntimeSnapshot();
			const auto offPath = output / L"defaultoff.json";
			if (!Check(off.running && off.firstFrameReady && !off.runtimeMetrics.enabled &&
				off.runtimeMetrics.allocatedBytes == 0 && off.runtimeMetrics.presentAttempts == 0 &&
				!ProductHost().WriteRuntimeMetrics(offPath.c_str()) && absent(offPath),
				"U3H03 defaultoff has no Session or export", failures)) return 1;
			StopProduct();

			// 容量非法仅禁诊断；不能钳成另一 population，产品必须仍可完成真实启动和 Stop。
			options.enableRuntimeMetrics = true;
			for (const std::size_t invalidCapacity : { std::size_t{ 0 }, std::size_t{ 32769 } })
			{
				options.runtimeMetricsMaximumSamples = invalidCapacity;
				if (!Check(StartProduct(drawpad, presentation, callbacks, options),
					"U3H04 invalid metrics capacity preserves product startup", failures)) return 1;
				const auto unavailable = ProductHost().RuntimeSnapshot().runtimeMetrics;
				StopProduct();
				const auto invalidPath = output / (invalidCapacity == 0 ? L"capacity-zero.json" : L"capacity-high.json");
				if (!Check(unavailable.enabled && unavailable.unavailable && unavailable.allocatedBytes == 0 &&
					!ProductHost().WriteRuntimeMetrics(invalidPath.c_str()) && absent(invalidPath),
					"U3H04 unavailable metrics refuses an empty success report", failures)) return 1;
			}
			options.enableHiddenTestContactInjection = true;
			std::uint64_t previousRun = 0;
			const auto readReport = [](const std::filesystem::path& path, Json::Value& value)
			{
				std::error_code error;
				const auto bytes = std::filesystem::file_size(path, error);
				if (error || bytes == 0 || bytes > 4u * 1024 * 1024) return false;
				std::ifstream file(path, std::ios::binary);
				Json::CharReaderBuilder reader;
				std::string parseError;
				return file && Json::parseFromStream(reader, file, &value, &parseError);
			};
			for (unsigned run = 1; run <= 2; ++run)
			{
				options.runtimeMetricsMaximumSamples = run == 1 ? 128 : 32768;
				if (!Check(StartProduct(drawpad, presentation, callbacks, options),
					"U3H05 metrics-on real Host starts", failures)) return 1;
				const auto initial = ProductHost().RuntimeSnapshot().runtimeMetrics;
				const auto livePath = output / (run == 1 ? L"live-one.json" : L"live-two.json");
				if (!Check(initial.enabled && !initial.unavailable && !initial.joined && !initial.sealed &&
					!initial.startupFailed && initial.runSerial != 0 && initial.runSerial != previousRun &&
					initial.contactSeen == 0 && initial.confirmed == 0 && initial.pending == 0 &&
					initial.frameSerial > 0 && initial.presentAttempts > 0 && initial.allocatedBytes > 0 &&
					initial.payloadByteUpperBound <= 32u * 1024 * 1024 &&
					initial.effectiveSamples == options.runtimeMetricsMaximumSamples &&
					initial.metadata.graphicsAvailable && initial.metadata.adapterAvailable &&
					initial.metadata.qpcFrequency > 0 &&
					initial.metadata.presentationMode == HostPresentationMode::UlwDirtyRect &&
					!ProductHost().WriteRuntimeMetrics(livePath.c_str()) && absent(livePath),
					"U3H05 fresh owner progress, budget and live-export rejection", failures)) return 1;
				previousRun = initial.runSerial;
				Bridge::ProductState state;
				state.tool = Bridge::Tool::SolidLine;
				state.selectionMode = false;
				state.widthDip = 2.0f;
				state.colorRgba = 0x000000FF;
				state.autoSaveEnabled = false;
				PublishProductState(state);
				if (!Check(WaitUntil([]
				{
					const auto snapshot = ProductHost().RuntimeSnapshot();
					return !snapshot.selectionMode && snapshot.workspace == Bridge::Workspace::Desktop &&
						snapshot.readyOutputTarget == HostOutputTarget::PrimaryDrawpad &&
						snapshot.readyOutputRevision == snapshot.requestedOutputRevision;
				}, 2s), "U3H06 actual primary drawing output ready", failures)) return 1;
				const auto before = ProductHost().RuntimeSnapshot();
				const auto send = [&](HiddenTestContactPhase phase, int x, int y)
				{
					DWORD process = 0;
					if (drawpad != service.Handle(Inkeys::Window::WindowRole::Drawpad) ||
						!GetWindowThreadProcessId(drawpad, &process) || process != GetCurrentProcessId()) return false;
					DWORD_PTR accepted = 0;
					SetLastError(ERROR_SUCCESS);
					// 参数只有值，无 timeout 后可能被 owner 迟用的栈 payload；不自动重发 Down。
					return SendMessageTimeoutW(drawpad, kDraw3HiddenTestContactMessage,
						static_cast<WPARAM>(phase) | kHiddenTestExternalPenFlag, MAKELPARAM(x, y),
						SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 2000, &accepted) != 0 && accepted == 0;
				};
				if (!Check(send(HiddenTestContactPhase::Down, 40, 48) && WaitUntil([]
				{
					return ProductHost().RuntimeSnapshot().runtimeMetrics.contactSeen == 1;
				}, 2s), "U3H06 true mailbox Down registered by Controller", failures)) return 1;
				if (!Check(send(HiddenTestContactPhase::Move, 160, 132) && WaitUntil([]
				{
					return ProductHost().RuntimeSnapshot().runtimeMetrics.confirmed == 1;
				}, 2s), "U3H06 real content reaches successful production Present", failures)) return 1;
				if (!Check(send(HiddenTestContactPhase::Up, 160, 132) && WaitUntil([before]
				{
					const auto snapshot = ProductHost().RuntimeSnapshot();
					return snapshot.inputRecycled == before.inputRecycled + 1 &&
						snapshot.currentPageHasContent;
				}, 2s), "U3H06 terminal is consumed and recycled", failures)) return 1;
				StopProduct();
				const auto sealed = ProductHost().RuntimeSnapshot().runtimeMetrics;
				if (!Check(sealed.joined && sealed.sealed && !sealed.startupFailed && !sealed.runFailed &&
					!sealed.unavailable && sealed.runSerial == initial.runSerial &&
					sealed.contactSeen == 1 && sealed.confirmed == 1 && sealed.pending == 0 &&
					sealed.invalid == 0 && sealed.contactDropped == 0 && sealed.pendingOverflow == 0,
					"U3H07 true Stop join seals exactly this run", failures)) return 1;
				const auto report = output / (run == 1 ? L"run-one.json" : L"run-two.json");
				Json::Value value;
				if (!Check(ProductHost().WriteRuntimeMetrics(report.c_str()) && readReport(report, value),
					"U3H08 production Session create-new offline export", failures)) return 1;
				Check(value["schemaVersion"].asUInt() == 2 &&
					value["coverage"]["contactSeen"].asUInt64() == 1 &&
					value["coverage"]["confirmed"].asUInt64() == 1 &&
					value["coverage"]["pending"].asUInt64() == 0 &&
					value["coverage"]["framesSeen"].asUInt64() > 0 &&
					value["summary"]["presentAttempts"].asUInt64() == sealed.presentAttempts &&
					value["input"]["downPublished"].asUInt64() == 1 &&
					value["input"]["movePublished"].asUInt64() == 1 &&
					value["input"]["terminalPublished"].asUInt64() == 1 &&
					value["input"]["recycled"].asUInt64() == 1 &&
					value["input"]["occupiedSlots"].asUInt64() == 0 &&
					value["landings"].size() == 1,
					"U3H08 raw real metrics and input baseline belong to one run", failures);
				Json::Value unchanged;
				Check(!ProductHost().WriteRuntimeMetrics(report.c_str()) && readReport(report, unchanged) &&
					value == unchanged, "U3H09 create-new refuses overwrite and preserves report", failures);
				if (failures) return 1; // 本 run 报告读取结束后才建立下一 Session。
			}
			const auto failedPath = output / L"failed-start.json";
			Check(!StartProduct(nullptr, presentation, callbacks, options) &&
				ProductHost().RuntimeSnapshot().runtimeMetrics.startupFailed &&
				!ProductHost().WriteRuntimeMetrics(failedPath.c_str()) && absent(failedPath),
				"U3H10 failed Start cannot export the previous sealed run", failures);
			StopProduct();
			service.StopAndJoin();
		}
		catch (...)
		{
			++failures;
			Report("FAIL", "U3H unexpected Host metrics smoke exception");
		}
		if (failures == 0) Report("PASS", "U3H real Host metrics lifecycle smoke");
		return failures == 0 ? 0 : 1;
	}

	int RunHiddenWindowIntegrationTest(bool eraserOnly) noexcept
	{
		// 隐藏验收不能弹出 CRT 调试对话框，所有断言改写入测试 stderr。
		_CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
		_CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
		_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
		int failures = 0;
		try
		{
			if (!eraserOnly) (void)CheckCompatibilityMouseWindow(failures);
			Inkeys::Window::Service service(64);
			const std::wstring processSuffix = std::to_wstring(GetCurrentProcessId());
			const auto makeSpecs = [&](bool dcompCompatible)
			{
				const std::wstring suffix = processSuffix + (dcompCompatible ? L".Dcomp" : L".Legacy");
				std::vector<Inkeys::Window::WindowSpec> specs;
				specs.push_back(MakeHiddenSpec(Inkeys::Window::WindowRole::MagnifierHost,
					L"Inkeys.Draw3.Hidden.Magnifier." + suffix, DefWindowProcW, 320, 240));
				specs.push_back(MakeHiddenSpec(Inkeys::Window::WindowRole::Freeze,
					L"Inkeys.Draw3.Hidden.Freeze." + suffix, DefWindowProcW, 320, 240));
				specs.push_back(MakeHiddenSpec(
					Inkeys::Window::WindowRole::DrawpadPresentation,
					L"Inkeys.Draw3.Hidden.Presentation." + suffix,
					DefWindowProcW, 320, 240));
				auto drawpadSpec = MakeHiddenSpec(Inkeys::Window::WindowRole::Drawpad,
					L"Inkeys.Draw3.Hidden.Drawpad." + suffix, HiddenDrawpadWindowProc, 320, 240);
				if (dcompCompatible) drawpadSpec.exStyle |= WS_EX_NOREDIRECTIONBITMAP;
				specs.push_back(std::move(drawpadSpec));
				return specs;
			};
			StyleContext styleContext{ &service };

			// 目标系统缺少 DComp API 时仍运行 legacy HWND/ULW 合同。
			const bool dcompAvailable = ShouldPreconfigureNoRedirectionBitmap();
			if (!Check(service.Start(makeSpecs(dcompAvailable)), "start initial hidden Window Service", failures))
				return 1;
			const HWND dcompMagnifierHost = service.Handle(Inkeys::Window::WindowRole::MagnifierHost);
			const HWND dcompFreeze = service.Handle(Inkeys::Window::WindowRole::Freeze);
			const HWND dcompPresentation = service.Handle(
				Inkeys::Window::WindowRole::DrawpadPresentation);
			const HWND dcompDrawpad = service.Handle(Inkeys::Window::WindowRole::Drawpad);
			Check(dcompMagnifierHost && dcompFreeze && dcompPresentation && dcompDrawpad,
				"initial hidden HWND creation", failures);
			Check(!IsWindowVisible(dcompMagnifierHost) && !IsWindowVisible(dcompFreeze) &&
				!IsWindowVisible(dcompPresentation) && !IsWindowVisible(dcompDrawpad),
				"initial HWND creation never shows UI", failures);

			if(eraserOnly)
			{
				RunMode(service,styleContext,dcompMagnifierHost,dcompFreeze,dcompDrawpad,dcompPresentation,
					HostPresentationMode::Automatic,dcompAvailable,false,false,failures,true);
				StopProduct();
				service.StopAndJoin();
				if(!Check(service.Start(makeSpecs(false)),"fresh ULW eraser service",failures))return 1;
				RunMode(service,styleContext,service.Handle(Inkeys::Window::WindowRole::MagnifierHost),
					service.Handle(Inkeys::Window::WindowRole::Freeze),
					service.Handle(Inkeys::Window::WindowRole::Drawpad),
					service.Handle(Inkeys::Window::WindowRole::DrawpadPresentation),
					HostPresentationMode::UlwDirtyRect,false,false,false,failures,true);
				StopProduct();service.StopAndJoin();
				if(failures==0)Report("PASS","DIP eraser actual cursor, idle scheduling, geometry footprint and Undo/Redo");
				return failures==0?0:1;
			}
			Check(service.SetDrawpadSurfaceVisibility(
				Inkeys::Window::DrawpadSurfaceVisibility::Presentation) &&
				!IsWindowVisible(dcompDrawpad) && IsWindowVisible(dcompPresentation),
				"presentation visibility selects only the auxiliary window", failures);
			Check(service.SetDrawpadSurfaceVisibility(
				Inkeys::Window::DrawpadSurfaceVisibility::Primary) &&
				IsWindowVisible(dcompDrawpad) && !IsWindowVisible(dcompPresentation),
				"primary visibility selects only the Drawpad window", failures);
			Check(service.SetDrawpadSurfaceVisibility(
				Inkeys::Window::DrawpadSurfaceVisibility::Hidden) &&
				!IsWindowVisible(dcompDrawpad) && !IsWindowVisible(dcompPresentation),
				"hidden visibility leaves both windows hidden", failures);
			if (dcompAvailable)
			{
				GraphicsDeviceResources graphics;
				if (!Check(InitializeGraphicsDevice(graphics, false),
					"DComp dirty-rect test creates a real WARP device", failures)) return 1;
				InkRenderer renderer;
				TransparentPresentationController presentation;
				TransparentPresentationOptions options;
				options.requireMode = true;
				options.requiredMode = TransparentPresentMode::DirectCompositionVisualTree;
				options.enableHardwareAcceleration = false;
				options.enableWaitableWait = false;
				if (Check(presentation.Initialize(dcompDrawpad, dcompPresentation, graphics, renderer,
					320, 240, { &styleContext, &ApplyDrawpadStyle }, options),
					"DComp dirty-rect test initializes the real swap chain", failures))
				{
					const RECT full{ 0, 0, 320, 240 };
					renderer.ClearRTV(renderer.backBufferRTV.Get(), { 0, 0, 0, 0 });
					if (Check(presentation.Present(full, true), "DComp initial full present succeeds", failures))
					{
						const std::array<RECT, 2> dirtyRects{ RECT{ 0, 0, 16, 16 }, RECT{ 300, 220, 320, 240 } };
						renderer.ClearRTV(renderer.layerL2RTV.Get(), { 1, 0, 0, 1 });
						for (const RECT& rect : dirtyRects)
							renderer.CopyResource(renderer.backBufferTexture.Get(), renderer.layerL2Texture.Get(), rect);
						Check(presentation.LastFrameOverlaySummary().count == 0,
							"present without overlays reports an empty overlay summary", failures);
						// C3a：呈现端能看到本帧叠加物；现有后端只记录摘要，提交结果不变。
						FrameOverlaySet overlays;
						overlays.Add({ FrameOverlayKind::LaserTip, RECT{}, false });
						overlays.Add({ FrameOverlayKind::DrawingCursor, dirtyRects[0], true });
						Check(presentation.Present(dirtyRects, false, 0, nullptr, nullptr, &overlays),
							"DComp presents two disjoint dirty rects", failures);
						const auto overlaySummary = presentation.LastFrameOverlaySummary();
						Check(overlaySummary.count == 1 && overlaySummary.redrawCount == 1 &&
							overlaySummary.kindCounts[static_cast<size_t>(FrameOverlayKind::DrawingCursor)] == 1 &&
							overlaySummary.bounds.right == dirtyRects[0].right,
							"presentation records the frame overlay summary", failures);
						const auto observation = presentation.LastPresentObservation();
						Check(observation.usedDirtyRect && observation.dirtyRectCount == dirtyRects.size(),
							"DComp reports both submitted dirty rects", failures);
					}
				}
				presentation.Shutdown();
			}
			RunMode(service, styleContext, dcompMagnifierHost, dcompFreeze, dcompDrawpad,
				dcompPresentation,
				HostPresentationMode::Automatic, dcompAvailable, true, false, failures);
			if (dcompAvailable)
				RunMode(service, styleContext, dcompMagnifierHost, dcompFreeze, dcompDrawpad,
					dcompPresentation,
					HostPresentationMode::DirectCompositionVisualTree, true, false, false, failures);
			if (dcompAvailable)
			{
				// Windows 可能把创建期 NOREDIRECTIONBITMAP 固化；回调结果必须与真实样式一致。
				const bool clearReported = service.SetExtendedStyleFlags(
					Inkeys::Window::WindowRole::Drawpad, 0, WS_EX_NOREDIRECTIONBITMAP);
				const bool clearApplied = (static_cast<DWORD>(GetWindowLongPtrW(
					dcompDrawpad, GWL_EXSTYLE)) & WS_EX_NOREDIRECTIONBITMAP) == 0;
				Check(clearReported == clearApplied,
					"Window Service reports immutable DComp style truthfully", failures);
				if (!clearApplied)
				{
					// 已绑定 DComp 的 HWND 不能直接切换 ULW；先验证失败清理，再重建唯一 legacy HWND。
					const HostStyleCallbacks callbacks{ &styleContext, &ApplyDrawpadStyle };
					HostStartOptions legacyOnDcompOptions{ HostPresentationMode::UlwDirtyRect };
					legacyOnDcompOptions.allowDirectComposition = false;
					Check(!StartProduct(dcompDrawpad, dcompPresentation, callbacks,
						legacyOnDcompOptions),
						"legacy presenter rejects immutable DComp HWND", failures);
					Check(!ProductRunning() && !ProductFirstFrameReady(),
						"failed legacy startup fully stops Draw3 host", failures);
				}
			}
			StopProduct();
			service.StopAndJoin();
			Check(!IsWindow(dcompMagnifierHost) && !IsWindow(dcompFreeze) &&
				!IsWindow(dcompPresentation) && !IsWindow(dcompDrawpad),
				"Window Service destroys initial hidden HWNDs", failures);

			// ULW 需要可切换的初始重定向表面；停止上一宿主后重建唯一的测试 Drawpad HWND。
			if (!Check(service.Start(makeSpecs(false)), "start legacy-compatible hidden Window Service", failures))
				return 1;
			const HWND legacyMagnifierHost = service.Handle(Inkeys::Window::WindowRole::MagnifierHost);
			const HWND legacyFreeze = service.Handle(Inkeys::Window::WindowRole::Freeze);
			const HWND legacyPresentation = service.Handle(
				Inkeys::Window::WindowRole::DrawpadPresentation);
			const HWND legacyDrawpad = service.Handle(Inkeys::Window::WindowRole::Drawpad);
			Check(legacyMagnifierHost && legacyFreeze && legacyPresentation && legacyDrawpad,
				"hidden legacy HWND creation", failures);
			Check(!IsWindowVisible(legacyMagnifierHost) && !IsWindowVisible(legacyFreeze) &&
				!IsWindowVisible(legacyPresentation) && !IsWindowVisible(legacyDrawpad),
				"legacy HWND creation never shows UI", failures);
			RunMode(service, styleContext, legacyMagnifierHost, legacyFreeze, legacyDrawpad,
				legacyPresentation,
				HostPresentationMode::Automatic, false, false, false, failures);
			const HostStyleCallbacks legacyCallbacks{ &styleContext, &ApplyDrawpadStyle };
			const HostPresentationMode disabledModes[] = {
				HostPresentationMode::DwmBlurBehind
			};
			for (const HostPresentationMode disabledMode : disabledModes)
			{
				if (disabledMode == HostPresentationMode::DwmBlurBehind && IsWin7DwmAvailable())
				{
					RunMode(service, styleContext, legacyMagnifierHost, legacyFreeze, legacyDrawpad,
						legacyPresentation, disabledMode, false, false, false, failures);
					continue;
				}
				// 不受支持的玻璃路径必须在附着 HWND 前拒绝。
				const auto styleCallsBefore = styleContext.callCount.load(std::memory_order_acquire);
				const auto windowStyleBefore = GetWindowLongPtrW(legacyDrawpad, GWL_EXSTYLE);
				const HANDLE tabletPropertyBefore = GetProp(
					legacyDrawpad, MICROSOFT_TABLETPENSERVICE_PROPERTY);
				HostStartOptions disabledOptions{ disabledMode };
				disabledOptions.allowDirectComposition = false;
				Check(!StartProduct(legacyDrawpad, legacyPresentation, legacyCallbacks,
					disabledOptions), "forced DWM presenter is disabled", failures);
				Check(!ProductRunning() && !ProductFirstFrameReady(),
					"rejected DWM startup fully stops Draw3 host", failures);
				Check(styleContext.callCount.load(std::memory_order_acquire) == styleCallsBefore,
					"rejected DWM startup does not configure HWND", failures);
				Check(GetWindowLongPtrW(legacyDrawpad, GWL_EXSTYLE) == windowStyleBefore &&
					GetProp(legacyDrawpad, MICROSOFT_TABLETPENSERVICE_PROPERTY) == tabletPropertyBefore,
					"rejected DWM startup preserves HWND style and tablet property", failures);
				StopProduct();
			}
			RunMode(service, styleContext, legacyMagnifierHost, legacyFreeze, legacyDrawpad,
				legacyPresentation,
				HostPresentationMode::UlwDirtyRect, false, true, true, failures);
			StopProduct();
			service.StopAndJoin();
			Check(!IsWindow(legacyMagnifierHost) && !IsWindow(legacyFreeze) &&
				!IsWindow(legacyPresentation) && !IsWindow(legacyDrawpad),
				"Window Service destroys legacy-compatible hidden HWNDs", failures);
		}
		catch (...)
		{
			StopProduct();
			++failures;
			Report("FAIL", "unexpected hidden integration exception");
		}
		if (failures == 0) Report("PASS", "all hidden integration checks");
		return failures == 0 ? 0 : 1;
	}
	int RunShapeFocusHiddenTest() noexcept
	{
		_CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
		_CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
		_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
		int failures = 0;
		Check(Detail::IsTouchpadNavigationStopMessage(Detail::kTouchpadNavigationMessage,7) &&
			!Detail::IsTouchpadNavigationStopMessage(Detail::kTouchpadNavigationMessage,6) &&
			!Detail::IsTouchpadNavigationStopMessage(Detail::kMouseInputOwnerMessage,7),
			"SF00 stop gate classifies only touchpad stop, not ordinary update or another message",failures);
		try
		{
			Inkeys::Window::Service service(64);
			StyleContext style{ &service };
			struct StopBeforeWindowDestruction
			{
				Inkeys::Window::Service& service;
				~StopBeforeWindowDestruction() { StopProduct(); service.StopAndJoin(); }
			} stopGuard{ service };
			const std::wstring suffix = std::to_wstring(GetCurrentProcessId()) + L".ShapeFocus";
			std::vector<Inkeys::Window::WindowSpec> specs;
			specs.push_back(MakeHiddenSpec(Inkeys::Window::WindowRole::MagnifierHost,
				L"Inkeys.Draw3.Hidden.Magnifier." + suffix, DefWindowProcW, 320, 240));
			specs.push_back(MakeHiddenSpec(Inkeys::Window::WindowRole::Freeze,
				L"Inkeys.Draw3.Hidden.Freeze." + suffix, DefWindowProcW, 320, 240));
			specs.push_back(MakeHiddenSpec(Inkeys::Window::WindowRole::DrawpadPresentation,
				L"Inkeys.Draw3.Hidden.Presentation." + suffix, DefWindowProcW, 320, 240));
			specs.push_back(MakeHiddenSpec(Inkeys::Window::WindowRole::Drawpad,
				L"Inkeys.Draw3.Hidden.Drawpad." + suffix, DrawpadMsgCallback, 320, 240));
			if (!Check(service.Start(specs), "SF00 create invisible legacy Window Service", failures)) return 1;
			const HWND drawpad = service.Handle(Inkeys::Window::WindowRole::Drawpad);
			const HWND presentation = service.Handle(Inkeys::Window::WindowRole::DrawpadPresentation);
			const HostStyleCallbacks callbacks{ &style, &ApplyDrawpadStyle };
			HostStartOptions options{ HostPresentationMode::UlwDirtyRect };
			options.allowDirectComposition = false;
			options.enableHiddenTestContactInjection = true;
			// 白板退出需有真实持久化worker；仅写本次构建产物旁的独立测试目录。
			wchar_t imagePath[MAX_PATH]{};
			if (!GetModuleFileNameW(nullptr,imagePath,MAX_PATH)) return 1;
			const auto storageRoot=std::filesystem::path(imagePath).parent_path()/(L"ShapeFocus-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
			std::filesystem::create_directories(storageRoot);options.autoSaveRoot=storageRoot.wstring();
			if (!Check(StartProduct(drawpad, presentation, callbacks, options), "SF01 real Host starts", failures)) return 1;
			Bridge::ProductState state;
			state.tool = Bridge::Tool::Shape;
			state.shapeTool.preset = draw3::shapes::PresetKind::Rectangle;
			state.shapeTool.creationMode = draw3::shapes::DefaultCreationMode(draw3::shapes::PresetKind::Rectangle);
			state.shapeStyle.width = 3; state.shapeStyle.strokeRgb = 0x1E8CDCu; state.shapeStyle.strokeOpacity = 1;
			state.selectionMode = false;
			state.autoSaveEnabled = false;
			PublishProductState(state);
			if (!Check(WaitUntil([]
			{
				const auto snapshot = ProductHost().RuntimeSnapshot();
				return !snapshot.selectionMode && snapshot.readyOutputTarget == HostOutputTarget::PrimaryDrawpad &&
					snapshot.readyOutputRevision == snapshot.requestedOutputRevision;
			}, 3s), "SF02 primary drawing output ready", failures)) return 1;
			const auto send = [&](HiddenTestContactPhase phase, int x, int y)
			{
				DWORD_PTR accepted = 0;
				return SendMessageTimeoutW(drawpad, kDraw3HiddenTestContactMessage,
					static_cast<WPARAM>(phase) | kHiddenTestExternalPenFlag, MAKELPARAM(x, y),
					SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 2000, &accepted) != 0 && accepted == 0;
			};
			const auto editorOpen = []
			{
				const auto shape = ProductShapeUiSnapshot();
				// 逐点构造也有 object，必须等待 Complete 真正消费后再认定普通编辑器已打开。
				return shape && shape->object && !shape->construction.active && !shape->drawingPreview &&
					!shape->editGestureActive && !ProductHost().RuntimeSnapshot().pen.active;
			};
			const auto editorClosed = []
			{
				const auto shape = ProductShapeUiSnapshot();
				return !shape || !shape->object;
			};
			// 画一个矩形；抬笔后应自动进入编辑，且对象只在焦点层（无 tile 重放、无落定）。
			unsigned shapes = 0;
			const auto drawShape = [&](int x, int y, const char* name)
			{
				const auto before = SnapshotShapePreviewMetrics();
				const auto restores = CompositionRestoreCallsTotal();
				++shapes;
				const bool posted = send(HiddenTestContactPhase::Down, x, y) && send(HiddenTestContactPhase::Move, x + 30, y + 20) &&
					send(HiddenTestContactPhase::Move, x + 70, y + 50) && send(HiddenTestContactPhase::Up, x + 70, y + 50);
				const bool opened = posted && WaitUntil([&]
				{
					return editorOpen() && SnapshotShapePreviewMetrics().focusDraws > before.focusDraws;
				}, 3s);
				return Check(opened && CompositionRestoreCallsTotal() == restores &&
					ProductHost().RuntimeSnapshot().currentPageHasContent, name, failures);
			};
			const auto publish = [](Inkeys::Drawing::Draw3::ShapeUiAction action)
			{
				for (int attempt = 0; attempt < 50; ++attempt)
				{
					const auto result = PublishShapeUiAction(action);
					if (result == Bridge::CommandResult::Accepted) return true;
					if (result != Bridge::CommandResult::QueueFull) return false;
					std::this_thread::sleep_for(5ms);
				}
				return false;
			};
			// 在编辑器首次发布的同一个绘制线程回调读取Host真值，不用轮询等可用性最终变为true。
			struct AvailabilityProbe
			{
				std::atomic_uint missingUndo{0}, observedEditors{0};
				~AvailabilityProbe() { SetShapeUiRefreshCallback(nullptr,nullptr); }
			} availabilityProbe;
			SetShapeUiRefreshCallback([](void* context) noexcept
			{
				auto& probe = *static_cast<AvailabilityProbe*>(context);
				const auto snapshot = ProductShapeUiSnapshot();
				if (snapshot && snapshot->object && !snapshot->construction.active && !snapshot->drawingPreview)
				{
					++probe.observedEditors;
					if (!ProductHost().RuntimeSnapshot().canUndo) ++probe.missingUndo;
				}
			},&availabilityProbe);
			ResetShapePreviewMetrics();
			if (!drawShape(40, 40, "SF03 completed rectangle opens editor with the object only in the focus layer")) return 1;
			// 手势：Begin + 40 次 Preview + Commit；全程无页面复制、无清缓存、无 tile 重放。
			{
				const auto snapshot = ProductShapeUiSnapshot();
				const draw3::shapes::EditHandle* handle = nullptr;
				// 取右下角缩放点向外拖，保证候选始终是有效矩形。
				if (snapshot) for (const auto& h : snapshot->handles)
					if ((h.kind == draw3::shapes::EditHandleKind::Scale || h.kind == draw3::shapes::EditHandleKind::Vertex) && (!handle || h.position.x + h.position.y > handle->position.x + handle->position.y)) handle = &h;
				if (!Check(snapshot && handle, "SF04 editor exposes a scale handle", failures)) return 1;
				const auto before = SnapshotShapePreviewMetrics();
				const auto restores = CompositionRestoreCallsTotal();
				const auto revision = snapshot->object->revision;
				Inkeys::Drawing::Draw3::ShapeUiAction action;
				action.identity = snapshot->identity; action.handleId = handle->id; action.down = action.point = handle->position;
				action.kind = Inkeys::Drawing::Draw3::ShapeUiActionKind::BeginEdit;
				bool posted = publish(action) && WaitUntil([] { const auto s = ProductShapeUiSnapshot(); return s && s->editGestureActive; }, 2s);
				action.kind = Inkeys::Drawing::Draw3::ShapeUiActionKind::PreviewEdit;
				for (int step = 1; posted && step <= 40; ++step)
				{
					action.point = { handle->position.x + step * 2.0f, handle->position.y + step * 1.0f };
					posted = publish(action);
					if (step % 4 == 0) std::this_thread::sleep_for(8ms); // 模拟 move 高于帧率的突发：每帧仍只执行最新预览。
				}
				action.kind = Inkeys::Drawing::Draw3::ShapeUiActionKind::CommitEdit;
				posted = posted && publish(action);
				const bool committed = posted && WaitUntil([revision]
				{
					const auto s = ProductShapeUiSnapshot();
					return s && s->object && !s->editGestureActive && s->object->revision > revision;
				}, 3s);
				const auto after = SnapshotShapePreviewMetrics();
				Check(committed, "SF05 drag gesture commits through the production controller", failures);
				Check(after.canvasCopies == before.canvasCopies && after.compositionDiscards == before.compositionDiscards &&
					CompositionRestoreCallsTotal() == restores, "SF06 edit session never copies the page, wipes caches or replays tiles", failures);
				Check(after.focusExecuted > before.focusExecuted && after.legacyExecuted == before.legacyExecuted &&
					after.focusFallbacks == 0 && after.maxPerFrame <= 1, "SF07 previews draw only the focus layer, at most one per frame", failures);
				Check(after.materializations == before.materializations, "SF08 commit keeps the object in the focus layer", failures);
				std::fprintf(stderr, "[Draw3Hidden] shape-focus previews_sent=40 executed=%llu coalesced_bridge=%llu coalesced_draw=%llu max_per_frame=%llu max_pending=%llu latency_samples=%llu latency_avg_us=%llu latency_max_us=%llu\n",
					static_cast<unsigned long long>(after.focusExecuted - before.focusExecuted),
					static_cast<unsigned long long>(after.bridgeCoalesced - before.bridgeCoalesced),
					static_cast<unsigned long long>(after.controllerCoalesced - before.controllerCoalesced),
					static_cast<unsigned long long>(after.maxPerFrame), static_cast<unsigned long long>(after.maxPendingInBridge),
					static_cast<unsigned long long>(after.latencySamples),
					static_cast<unsigned long long>(after.latencySamples ? after.latencyTotalMicroseconds / after.latencySamples : 0),
					static_cast<unsigned long long>(after.latencyMaxMicroseconds));
			}
			// 每个失焦触发：先关闭编辑框，再落定（或撤销/重建时丢弃）焦点层，且不重放 tile。
			const auto expectEnd = [&](const char* name, std::uint64_t materialized, std::uint64_t dropped, std::uint64_t undone)
			{
				const auto before = SnapshotShapePreviewMetrics();
				return [&, name, materialized, dropped, undone, before]
				{
					const bool closed = WaitUntil(editorClosed, 3s) && WaitUntil([&]
					{
						const auto now = SnapshotShapePreviewMetrics();
						return now.materializations - before.materializations == materialized &&
							now.focusDrops - before.focusDrops >= dropped && now.focusUndoDrops - before.focusUndoDrops == undone;
					}, 3s);
					const auto now = SnapshotShapePreviewMetrics();
					if (!closed) std::fprintf(stderr, "[Draw3Hidden] %s materialized=%llu dropped=%llu undone=%llu\n", name,
						static_cast<unsigned long long>(now.materializations - before.materializations),
						static_cast<unsigned long long>(now.focusDrops - before.focusDrops),
						static_cast<unsigned long long>(now.focusUndoDrops - before.focusUndoDrops));
					return Check(closed && now.focusFallbacks == 0, name, failures);
				};
			};
			// Esc / 关闭浮层：CloseEditor。
			{
				const auto restores = CompositionRestoreCallsTotal();
				auto verify = expectEnd("SF09 Esc closes the editor and materializes once", 1, 0, 0);
				Inkeys::Drawing::Draw3::ShapeUiAction close;
				close.kind = Inkeys::Drawing::Draw3::ShapeUiActionKind::CloseEditor; close.identity = ProductShapeUiSnapshot()->identity;
				publish(close); verify();
				Check(CompositionRestoreCallsTotal() == restores && ProductHost().RuntimeSnapshot().currentPageHasContent,
					"SF10 materialize rasterizes into L2 without tile replay and keeps document content", failures);
			}
			// 第六轮：框外第一下只结束编辑，下一次独立接触才可新建图形。
			drawShape(150, 40, "SF11 second rectangle opens a new editor");
			{
				const auto before = SnapshotShapePreviewMetrics();
				const auto previous = ProductShapeUiSnapshot();
				const auto contentRevision = ProductHost().RuntimeSnapshot().contentRevision;
				send(HiddenTestContactPhase::Down,150,140); send(HiddenTestContactPhase::Move,220,190); send(HiddenTestContactPhase::Up,220,190);
				Check(WaitUntil(editorClosed,3s),"SF12 outside contact closes editor without creating another shape",failures);
				const auto finished = ProductShapeUiSnapshot();
				Check(previous && finished && finished->finishedEditingSession == previous->identity.session &&
					ProductHost().RuntimeSnapshot().contentRevision == contentRevision,
					"SF12 outside contact publishes tool-restoration identity and no replacement focus object",failures);
				Check(SnapshotShapePreviewMetrics().materializations == before.materializations + 1, "SF12 exactly one materialization for the closed editor", failures);
				// 此 fixture 直接发布 Bridge 工具，不运行主栏恢复队列；显式保留 Shape 工具以继续事务回归。
				drawShape(150,140,"SF12b subsequent independent contact opens a new editor");
			}
			// 编辑中撤销该对象：丢弃 L1，L2 不动（不重放、不落定）。
			{
				const auto restores = CompositionRestoreCallsTotal();
				auto verify = expectEnd("SF13 undo during edit drops the focus layer without touching L2", 0, 1, 1);
				Check(PublishProductCommand(Bridge::CommandType::Undo) == Bridge::CommandResult::Accepted, "SF13 publish Undo", failures);
				verify();
				Check(CompositionRestoreCallsTotal() == restores && ProductHost().RuntimeSnapshot().currentPageHasContent,
					"SF14 undo of the focus object is CPU-only; earlier materialized shapes remain", failures);
			}
			// 切换工具。
			drawShape(40, 140, "SF15 rectangle before tool switch");
			{
				auto verify = expectEnd("SF16 tool switch materializes", 1, 0, 0);
				auto pen = state; pen.tool = Bridge::Tool::Pen; PublishProductState(pen); verify();
				PublishProductState(state);
			}
			// 进入选择模式。
			drawShape(220, 100, "SF17 rectangle before selection mode");
			{
				auto verify = expectEnd("SF18 selection mode materializes", 1, 0, 0);
				auto selection = state; selection.selectionMode = true; PublishProductState(selection); verify();
				PublishProductState(state);
				WaitUntil([] { return !ProductHost().RuntimeSnapshot().selectionMode; }, 2s);
			}
			// 画布外失焦（PPT 放映按键、窗口最小化共用同一入口）。
			drawShape(60, 90, "SF19 rectangle before external focus loss");
			{
				auto verify = expectEnd("SF20 external focus loss materializes", 1, 0, 0);
				RequestShapeEditorFocusLoss(); verify();
			}
			// Redo 不可用时的 Clear。
			drawShape(120, 90, "SF21 rectangle before Clear");
			{
				auto verify = expectEnd("SF22 Clear materializes before clearing", 1, 0, 0);
				Check(PublishProductCommand(Bridge::CommandType::Clear) == Bridge::CommandResult::Accepted, "SF22 publish Clear", failures);
				verify();
				Check(WaitUntil([] { return !ProductHost().RuntimeSnapshot().currentPageHasContent; }, 2s), "SF23 Clear leaves no content", failures);
			}
			// 尺寸变化：L2 从文档整体重建（含该项），焦点层只丢弃，绝不重复绘制。
			drawShape(80, 60, "SF24 rectangle before resize");
			{
				auto verify = expectEnd("SF25 resize drops the focus layer and rebuilds L2 from the document", 0, 1, 0);
				SetWindowPos(drawpad, nullptr, 0, 0, 360, 260, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
				verify();
				Check(ProductHost().RuntimeSnapshot().currentPageHasContent, "SF26 resized page still contains the shape", failures);
			}
			// 同一真实Host路径覆盖立即Undo与CloseEditor+Undo FIFO；均不等待编辑器动画或定时器。
			for (auto workspace : {Bridge::Workspace::Desktop,Bridge::Workspace::Whiteboard})
			{
				if (workspace != state.workspace)
				{
					state.workspace = workspace; PublishProductState(state); PublishProductWorkspace(workspace);
					Check(WaitUntil([&]{ const auto s=ProductHost().RuntimeSnapshot();return s.workspace==workspace&&!s.whiteboardLoadPending&&!s.commandScenePending; },3s),"SF27 hidden workspace ready",failures);
					// 真实产品由IdtState确认主题token；独立fixture也必须完成同一门禁，不能绕过准入。
					state.whiteboardStyle=ProductHost().RuntimeSnapshot().whiteboardStyle;PublishProductState(state);
					Check(WaitUntil([]{return ProductHost().RuntimeSnapshot().presentationInputReady;},3s),"SF27 matching whiteboard theme acknowledged",failures);
				}
				for (bool closeFirst : {false,true})
				{
					if (!drawShape(60,60,"SF28 immediate Undo fixture opens editor")) continue;
					const auto before = ProductHost().RuntimeSnapshot();
					Check(before.canUndo,"SF29 Undo already available before CloseEditor or any wait",failures);
					const auto begin = std::chrono::steady_clock::now();
					if(closeFirst){ShapeUiAction close;close.kind=ShapeUiActionKind::CloseEditor;close.identity=ProductShapeUiSnapshot()->identity;Check(publish(close),"SF30 immediate checkmark accepted",failures);}
					Check(PublishProductCommand(Bridge::CommandType::Undo)==Bridge::CommandResult::Accepted,"SF31 immediate Undo accepted",failures);
					Check(WaitUntil([&]{const auto s=ProductHost().RuntimeSnapshot();return s.undoCommandCount>before.undoCommandCount&&s.canRedo&&editorClosed();},3s),"SF32 immediate Undo executes and exposes Redo",failures);
					std::fprintf(stderr,"[Draw3Hidden] shape-undo workspace=%u close=%u elapsed_us=%lld\n",unsigned(workspace),unsigned(closeFirst),static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-begin).count()));
				}
			}
			// 控件动作与下一条物理接触在真实Run中交替，覆盖上一轮helper测试未经过的生产分派。
			state.shapeTool.preset=draw3::shapes::PresetKind::Polygon;state.shapeTool.creationMode=draw3::shapes::CreationMode::Points;
			PublishProductState(state);const auto desired=ProductHost().ProductBridge().Snapshot().revision;
			Check(WaitUntil([&]{return ProductHost().RuntimeSnapshot().appliedProductRevision>=desired;},3s),"SF35 point tool applied",failures);
			unsigned expectedPoints=0;
			for(auto point : {POINT{50,50},POINT{160,50},POINT{160,160}})
			{
				++expectedPoints;send(HiddenTestContactPhase::Down,point.x,point.y);send(HiddenTestContactPhase::Up,point.x,point.y);
				Check(WaitUntil([&]{const auto s=ProductShapeUiSnapshot();return s&&s->construction.active&&!s->constructionContactActive&&s->handles.size()==expectedPoints;},3s),"SF36 physical point confirmed",failures);
			}
			const auto construction=ProductShapeUiSnapshot();
			if(construction&&construction->construction.active&&construction->handles.size()==3)
			{
				ShapeUiAction drag;drag.identity=construction->identity;drag.handleId=1000;drag.down={50,50};drag.point={65,70};
				drag.kind=ShapeUiActionKind::ConstructionBeginPointEdit;Check(publish(drag),"SF37 point handle Down accepted",failures);
				drag.kind=ShapeUiActionKind::ConstructionPreviewPointEdit;Check(publish(drag),"SF38 point handle Move accepted",failures);
				drag.kind=ShapeUiActionKind::ConstructionCommitPointEdit;Check(publish(drag),"SF39 point handle Up accepted",failures);
				const auto pointIs=[&](float x,float y){const auto s=ProductShapeUiSnapshot();return s&&s->construction.active&&!s->constructionContactActive&&s->handles.size()==3&&s->handles[0].position==draw3::shapes::Vec2{x,y};};
				Check(WaitUntil([&]{return pointIs(65,70);},3s),"SF40 point edit preserves construction and vertex count",failures);
				Check(ProductHost().RuntimeSnapshot().canUndo,"SF41 main-bar equivalent Undo gate is enabled for construction edit",failures);
				PublishProductCommand(Bridge::CommandType::Undo);Check(WaitUntil([&]{return pointIs(50,50);},3s),"SF41 construction edit Undo through real command dispatcher",failures);
				Check(ProductHost().RuntimeSnapshot().canRedo,"SF42 main-bar equivalent Redo gate follows construction session",failures);
				PublishProductCommand(Bridge::CommandType::Redo);Check(WaitUntil([&]{return pointIs(65,70);},3s),"SF42 construction edit Redo through real command dispatcher",failures);
				send(HiddenTestContactPhase::Down,50,160);send(HiddenTestContactPhase::Up,50,160);
				Check(WaitUntil([]{const auto s=ProductShapeUiSnapshot();return s&&s->construction.active&&!s->constructionContactActive&&s->handles.size()==4;},3s),"SF43 drawing continues after control-point edit",failures);
				const auto ready=ProductShapeUiSnapshot();ShapeUiAction finish;finish.identity=ready->identity;finish.kind=ShapeUiActionKind::ConstructionComplete;publish(finish);
				Check(WaitUntil(editorOpen,3s),"SF44 completed adjusted polygon enters ordinary editor",failures);
			}
			// 后续检查针对零步骤构造；先按正式完成路径结束前一多边形，不能把失焦 Down 当新构造 Down。
			if (const auto previous = ProductShapeUiSnapshot(); previous && previous->object && !previous->construction.active)
			{
				ShapeUiAction close; close.identity=previous->identity; close.kind=ShapeUiActionKind::CloseEditor; close.finishEditing=true;
				Check(publish(close) && WaitUntil(editorClosed,3s),"SF44a completed polygon explicitly finishes before next construction",failures);
			}
			const auto beforeConstruction = ProductHost().RuntimeSnapshot();
			const bool downAccepted = send(HiddenTestContactPhase::Down,80,80);
			const bool constructionOpened = WaitUntil([]{const auto s=ProductShapeUiSnapshot();return s&&s->construction.active&&s->constructionContactActive;},3s);
			if (!Check(downAccepted && constructionOpened,"SF44b new construction becomes current command target",failures))
			{
				const auto ui = ProductShapeUiSnapshot(); const auto host = ProductHost().RuntimeSnapshot();
				std::fprintf(stderr,"[Draw3Hidden] SF44diagnostic accepted=%d ui=%d object=%d construct=%d contact=%d finished=%d session=%llu tool=%u selection=%d undo=%d fatal=%d inputReady=%d down=%llu/%llu terminal=%llu recycled=%llu pen=%d\n",
					downAccepted,int(bool(ui)),ui?int(ui->object.has_value()):0,ui?ui->construction.active:0,ui?ui->constructionContactActive:0,ui?ui->construction.finished:0,
					static_cast<unsigned long long>(ui?ui->identity.session:0),unsigned(host.appliedTool),host.selectionMode,host.canUndo,host.consumerFatal,host.presentationInputReady,
					static_cast<unsigned long long>(host.inputDownPublished),static_cast<unsigned long long>(beforeConstruction.inputDownPublished),static_cast<unsigned long long>(host.inputTerminalPublished),static_cast<unsigned long long>(host.inputRecycled),host.pen.active);
				// 失败也闭合已注入的真实接触，再让既有停产保护执行，不能留下 held Down。
				send(HiddenTestContactPhase::Cancelled,80,80);
				WaitUntil([]{return !ProductHost().RuntimeSnapshot().pen.active;},2s);
				return 1;
			}
			Check(!ProductHost().RuntimeSnapshot().canUndo,"SF44c zero-step construction cannot accidentally Undo earlier document object",failures);
			send(HiddenTestContactPhase::Cancelled,80,80);
			Check(WaitUntil([]{const auto s=ProductShapeUiSnapshot();return s&&!s->construction.active&&ProductHost().RuntimeSnapshot().canUndo;},3s),"SF44d construction cancel immediately restores document Undo availability",failures);
			state.shapeTool.preset=draw3::shapes::PresetKind::Triangle;state.shapeTool.creationMode=draw3::shapes::CreationMode::Drag;
			state.shapeTool.constraint=draw3::shapes::PlanarConstraint::Isosceles;PublishProductState(state);
			const auto triangleRevision=ProductHost().ProductBridge().Snapshot().revision;
			Check(WaitUntil([&]{return ProductHost().RuntimeSnapshot().appliedProductRevision>=triangleRevision;},3s),"SF45 triangle tool applied",failures);
			send(HiddenTestContactPhase::Down,50,50);send(HiddenTestContactPhase::Move,180,160);
			Check(WaitUntil([]{const auto s=ProductShapeUiSnapshot();return s&&s->drawingPreview&&s->object&&s->handles.size()==3&&!s->construction.active;},3s),"SF46 first triangle drag publishes read-only equal-side marker geometry",failures);
			send(HiddenTestContactPhase::Up,180,160);
			Check(WaitUntil([]{const auto s=ProductShapeUiSnapshot();return s&&s->object&&!s->drawingPreview&&!s->construction.active&&s->frameRect.valid&&std::any_of(s->handles.begin(),s->handles.end(),[](const auto& h){return h.kind==draw3::shapes::EditHandleKind::Rotate;});},3s),"SF47 same-position triangle Up restores completed editor frame and rotation handle",failures);
			Check(availabilityProbe.observedEditors>0 && availabilityProbe.missingUndo==0,"SF33 every initial editor publication already has Undo in Host snapshot",failures);
			Check(!IsWindowVisible(drawpad)&&!IsWindowVisible(presentation),"SF34 fixture windows remain invisible",failures);
			const auto stopping = ProductHost().RuntimeSnapshot();
			std::fprintf(stderr,"[Draw3Hidden] SF48 before-stop running=%d pen=%d down=%llu terminal=%llu recycled=%llu\n",stopping.running,stopping.pen.active,
				static_cast<unsigned long long>(stopping.inputDownPublished),static_cast<unsigned long long>(stopping.inputTerminalPublished),static_cast<unsigned long long>(stopping.inputRecycled));
			StopProduct();
			Check(!ProductRunning(),"SF48 real Host completes touchpad and mouse producer stop handshakes",failures);
			Report("PASS","SF48 owner stop acknowledgement returned before hidden HWND teardown");
		}
		catch (...)
		{
			++failures;
			Report("FAIL", "SF unexpected shape focus hidden test exception");
		}
		if (failures == 0) Report("PASS", "SF shape focus layer production wiring and focus-loss triggers");
		return failures == 0 ? 0 : 1;
	}
}
