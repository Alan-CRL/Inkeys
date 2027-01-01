// 本文件包含在 Window 模块实现中，状态和光标资源只在 overlay owner 线程访问。
namespace Inkeys::Window
{
	SIZE QueryWhiteboardCursorSize(UINT dpi) noexcept
	{
		using MetricsForDpi = int (WINAPI*)(int, UINT);
		static const auto metrics = reinterpret_cast<MetricsForDpi>(
			GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi"));
		return metrics ? SIZE{ metrics(SM_CXCURSOR, dpi), metrics(SM_CYCURSOR, dpi) }
			: SIZE{ GetSystemMetrics(SM_CXCURSOR), GetSystemMetrics(SM_CYCURSOR) };
	}

	namespace
	{
		constexpr UINT WhiteboardRefreshCursorMessage = WM_APP + 0x55d;

		bool WhiteboardMonitorBounds(RECT& bounds) noexcept
		{
			MONITORINFO info{ sizeof(info) };
			if (!GetMonitorInfoW(MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY), &info)) return false;
			bounds = info.rcMonitor;
			return true;
		}

		struct WhiteboardNative
		{
			const WindowSpec* spec = nullptr;
			WhiteboardWindowMachine machine;
			std::weak_ptr<Detail::ShellFullscreenState> fullscreen;

			void PublishFullscreen(HWND hwnd, bool invalidate = false) const noexcept
			{
				const auto state = fullscreen.lock();
				if (!state) return;
				Detail::ShellFullscreenState::Target window;
				window.hwnd = hwnd;
				window.generation = reinterpret_cast<std::uintptr_t>(GetPropW(hwnd, Detail::WindowGenerationProperty));
				if (!window.generation) return; // 创建消息早于 HWND 代次登记。
				window.thread = GetWindowThreadProcessId(hwnd, &window.process);
				// T3 已经显示窗口，Shell 无需等到 T5b 才获知全屏状态。
				const auto shownState = transaction && applied ? target : machine.Current();
				state->Publish(Detail::ShellFullscreenState::WhiteboardTarget(window,
					shownState == WhiteboardWindowState::Shown, IsWindowVisible(hwnd) != FALSE,
					IsIconic(hwnd) != FALSE), invalidate);
			}
			std::uint64_t nextTransaction = 0, sizeTransaction = 0, closeTransaction = 0;
			std::uint64_t transaction = 0, finishedTransaction = 0;
			bool finishedCommitted = false;
			WhiteboardWindowState target = WhiteboardWindowState::Closed;
			bool priorVisible = false, priorIconic = false, applied = false;
			WhiteboardPointer pointer = WhiteboardPointer::Mouse;
			bool dragging = false, visible = false;
			HCURSOR open = nullptr, grab = nullptr;

			bool LoadHands(UINT dpi) noexcept
			{
				const SIZE size = QueryWhiteboardCursorSize(dpi);
				const auto load = [&](int resource)
				{
					return static_cast<HCURSOR>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(resource),
						IMAGE_CURSOR, size.cx, size.cy, 0));
				};
				const HCURSOR newOpen = load(IDC_WHITEBOARD_HAND_OPEN);
				const HCURSOR newGrab = load(IDC_WHITEBOARD_HAND_GRAB);
				if (!newOpen || !newGrab)
				{
					if (newOpen) DestroyCursor(newOpen);
					if (newGrab) DestroyCursor(newGrab);
					return false;
				}
				// 指针可能正在捕获中，先换掉正在使用的旧句柄再释放。
				if (open && GetCursor() == open) SetCursor(newOpen);
				if (grab && GetCursor() == grab) SetCursor(newGrab);
				if (open) DestroyCursor(open);
				if (grab) DestroyCursor(grab);
				open = newOpen;
				grab = newGrab;
				return true;
			}

			void ApplyCursor(HWND hwnd) const
			{
				const auto policy = spec->whiteboardCursor
					? spec->whiteboardCursor(pointer, dragging) : WhiteboardCursor::SystemDefault;
				switch (policy)
				{
				case WhiteboardCursor::SystemDefault:
					// 把笔交还 USER32 的默认客户区处理，让系统选择笔指示器。
					DefWindowProcW(hwnd, WM_SETCURSOR, reinterpret_cast<WPARAM>(hwnd), MAKELPARAM(HTCLIENT, 0));
					break;
				case WhiteboardCursor::SystemHandOpen: SetCursor(open); break;
				case WhiteboardCursor::SystemHandGrab: SetCursor(grab); break;
				default: SetCursor(nullptr); break;
				}
			}

			void RefreshCursor(HWND hwnd) const
			{
				POINT point{};
				if (GetCapture() == hwnd || (GetCursorPos(&point) && WindowFromPoint(point) == hwnd))
					ApplyCursor(hwnd);
			}

			bool ObserveInput(UINT message, WPARAM wParam)
			{
				switch (message)
				{
				case WM_POINTERENTER: case WM_POINTERUPDATE: case WM_POINTERDOWN: case WM_POINTERUP:
				{
					using PointerType = BOOL (WINAPI*)(UINT32, POINTER_INPUT_TYPE*);
					static const auto getType = reinterpret_cast<PointerType>(
						GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetPointerType"));
					POINTER_INPUT_TYPE type{};
					if (!getType || !getType(GET_POINTERID_WPARAM(wParam), &type)) return false;
					pointer = type == PT_PEN ? WhiteboardPointer::Pen
						: type == PT_TOUCH ? WhiteboardPointer::Touch : WhiteboardPointer::Mouse;
					if (message == WM_POINTERDOWN || message == WM_POINTERUP)
						dragging = message == WM_POINTERDOWN && pointer == WhiteboardPointer::Mouse;
					break;
				}
				case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_LBUTTONUP:
				case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_MBUTTONDOWN: case WM_MBUTTONUP:
				case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
				{
					using InputSource = BOOL (WINAPI*)(INPUT_MESSAGE_SOURCE*);
					static const auto getSource = reinterpret_cast<InputSource>(
						GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetCurrentInputMessageSource"));
					INPUT_MESSAGE_SOURCE source{};
					if (getSource && getSource(&source) && source.deviceType != IMDT_UNAVAILABLE)
						pointer = source.deviceType == IMDT_PEN ? WhiteboardPointer::Pen
							: source.deviceType == IMDT_TOUCH ? WhiteboardPointer::Touch : WhiteboardPointer::Mouse;
					else
					{
						// Win7 没有设备来源查询，使用现有兼容鼠标消息签名区分笔和触摸。
						const auto extra = static_cast<ULONG_PTR>(GetMessageExtraInfo());
						pointer = Message::IsPenGeneratedMouseMessage(message, extra) ? WhiteboardPointer::Pen
							: Message::IsTouchGeneratedMouseMessage(message, extra) ? WhiteboardPointer::Touch : WhiteboardPointer::Mouse;
					}
					if (message == WM_LBUTTONUP) dragging = false;
					break;
				}
				case WM_TOUCH: pointer = WhiteboardPointer::Touch; break;
				case WM_CAPTURECHANGED: case WM_POINTERCAPTURECHANGED: case WM_CANCELMODE:
					dragging = false;
					break;
				default: return false;
				}
				return true;
			}

			void Notify(std::optional<WhiteboardIntentEvent> intent) const
			{
				if (intent && spec->whiteboardIntent) spec->whiteboardIntent(*intent);
			}

			bool BeginTransition(HWND hwnd, std::uint64_t id, WhiteboardWindowState next)
			{
				if (!machine.Begin(id, next)) return false;
				transaction = id;
				target = next;
				applied = false;
				priorVisible = IsWindowVisible(hwnd) != FALSE;
				priorIconic = IsIconic(hwnd) != FALSE;
				return true;
			}

			// Shell 可能先改变 iconic 再发 WM_SIZE。按当前交接阶段恢复窗口，直到产品确认可以显示新环境。
			void SetView(HWND hwnd, bool shown, bool iconic, std::uint64_t id)
			{
				sizeTransaction = id;
				if (iconic != (IsIconic(hwnd) != FALSE) || shown)
					ShowWindow(hwnd, iconic ? SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE);
				if (!shown) ShowWindow(hwnd, SW_HIDE);
				sizeTransaction = 0;
				visible = shown;
			}

			bool ApplyTransition(HWND hwnd, std::uint64_t id)
			{
				using State = WhiteboardWindowState;
				if (!id || id != transaction || machine.RestoringWithCloseQueued()) return false;
				if (applied) return true;
				const bool shown = target != State::Closed;
				const bool iconic = target == State::Minimized || (target == State::Closed && priorIconic);
				SetView(hwnd, shown, iconic, id);
				applied = (IsWindowVisible(hwnd) != FALSE) == shown && (IsIconic(hwnd) != FALSE) == iconic;
				if (applied && target == State::Shown && !SetForegroundWindow(hwnd))
					Log::TryFormat(Log::Level::Warn, Log::Module::Window,
						"[WhiteboardWindow] foreground denied tx={} hwnd=0x{:X}", id, reinterpret_cast<UINT_PTR>(hwnd));
				PublishFullscreen(hwnd);
				return applied && !machine.RestoringWithCloseQueued();
			}

			// 设置窗口刚挂到白板时仍留在原来的顺序。只抬白板这个根，由系统把它拥有的窗口带到上面；
			// 不激活，失败只影响本次顺序，不阻止交接。
			void Raise(HWND hwnd, std::uint64_t id) const noexcept
			{
				if (SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)) return;
				const DWORD error = GetLastError();
				Log::TryFormat(Log::Level::Warn, Log::Module::Window,
					"[WhiteboardWindow] operation=raise tx={} result=failed error={}", id, error);
			}

			bool RaiseTransition(HWND hwnd, std::uint64_t id) const noexcept
			{
				if (!id || id != transaction || !applied || target != WhiteboardWindowState::Shown) return false;
				Raise(hwnd, id);
				return true;
			}

			bool FinishTransition(HWND hwnd, std::uint64_t id, bool commit)
			{
				// 窗口动作可能已经生效，而回执在发布前过期。重发同一终态时不再派发排队意图。
				if (!transaction && id && id == finishedTransaction) return finishedCommitted == commit;
				if (!id || id != transaction || (commit && !applied)) return false;
				if (!commit)
				{
					SetView(hwnd, priorVisible, priorIconic, id);
					if ((IsWindowVisible(hwnd) != FALSE) != priorVisible || (IsIconic(hwnd) != FALSE) != priorIconic) return false;
				}
				finishedTransaction = id;
				finishedCommitted = commit;
				transaction = 0;
				applied = false;
				auto queued = machine.Finish(id, commit);
				PublishFullscreen(hwnd);
				Notify(queued);
				return true;
			}

			LRESULT Dispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
			{
				using State = WhiteboardWindowState;
				if (message == WM_DESTROY)
				{
					closeTransaction = transaction ? transaction : ++nextTransaction;
					if (!transaction) (void)machine.Begin(closeTransaction, State::Closed);
				}
				static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
				const bool republish = (taskbarCreated && message == taskbarCreated)
					|| (message == WM_ACTIVATE && LOWORD(wParam) != WA_INACTIVE);
				if (republish || message == WM_DESTROY) PublishFullscreen(hwnd, republish);
				if (message == WM_ERASEBKGND) return 1;
				if (message == WM_SETCURSOR)
				{
					if (LOWORD(lParam) != HTCLIENT) return DefWindowProcW(hwnd, message, wParam, lParam);
					ApplyCursor(hwnd);
					return TRUE;
				}
				if (message == WhiteboardRefreshCursorMessage)
				{
					if (wParam && wParam == reinterpret_cast<UINT_PTR>(GetPropW(hwnd, Detail::WindowGenerationProperty)))
						RefreshCursor(hwnd);
					return 0;
				}
				if (message == WM_CREATE && !LoadHands(Display::QueryEffectiveDpi(
					MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY)))) return -1;
				if (message == WM_DPICHANGED || message == WM_DISPLAYCHANGE)
				{
					const UINT dpi = message == WM_DPICHANGED ? LOWORD(wParam)
						: Display::QueryEffectiveDpi(MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY));
					(void)LoadHands(dpi);
					RECT rect{};
					if (WhiteboardMonitorBounds(rect) && SetWindowPos(hwnd, nullptr, rect.left, rect.top,
						rect.right - rect.left, rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE)
						&& spec->whiteboardGeometryChanged)
						spec->whiteboardGeometryChanged(hwnd, rect, dpi);
				}
				if (message == WM_WINDOWPOSCHANGED && !transaction && !sizeTransaction && !IsIconic(hwnd))
				{
					// Shell 可把隐藏 HWND 直接最小化；只保存最小化前的显隐，以便拒绝后还原。
					visible = IsWindowVisible(hwnd) != FALSE;
					if (visible && machine.Current() == State::Opening)
					{
						const auto id = ++nextTransaction;
						if (machine.Begin(id, State::Shown)) Notify(machine.Finish(id, true));
					}
				}
				if (message == WM_WINDOWPOSCHANGED) PublishFullscreen(hwnd);
				if (const auto event = DecodeWhiteboardIntent(message, wParam, message == WM_SIZE && IsIconic(hwnd)))
				{
					// 程序自身 ShowWindow 的同步回执不再次投递意图。回滚方向可以与事务目标相反。
					if (message != WM_SIZE || !sizeTransaction)
					{
						if (message != WM_SIZE)
						{
							Notify(machine.Request(*event));
							return 0;
						}
						const bool iconic = transaction ? (applied ? target == State::Minimized ||
							(target == State::Closed && priorIconic) : priorIconic) : machine.Current() == State::Minimized;
						if ((IsIconic(hwnd) != FALSE) != iconic)
						{
							// 普通窗口调整大小也会发 SIZE_RESTORED，只有 iconic 翻转代表 Shell 意图。
							Notify(machine.Request(*event));
							const bool shown = transaction ? (applied ? target != State::Closed : priorVisible) : visible;
							SetView(hwnd, shown, iconic, transaction ? transaction : ++nextTransaction);
							return 0;
						}
					}
				}
				const auto previousPointer = pointer;
				const bool previousDrag = dragging;
				const bool input = ObserveInput(message, wParam);
				if (previousDrag && !dragging && GetCapture() == hwnd) ApplyCursor(hwnd);
				const auto forward = spec->windowProc ? spec->windowProc : DefWindowProcW;
				const auto result = forward(hwnd, message, wParam, lParam);
				// 鼠标按下是否获得捕获，在 Draw3 转发返回后才能读到真实值。
				if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK)
					dragging = pointer == WhiteboardPointer::Mouse && GetCapture() == hwnd;
				if (message == Draw3SystemCursorRefreshMessage || (input &&
					(previousPointer != pointer || previousDrag != dragging || message == WM_CAPTURECHANGED)))
					RefreshCursor(hwnd);
				return result;
			}
		};

		LRESULT CALLBACK WhiteboardWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
		{
			auto* board = reinterpret_cast<WhiteboardNative*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
			if (message == WM_NCCREATE)
			{
				board = static_cast<WhiteboardNative*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
				SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(board));
				board->machine.CreatedHidden();
			}
			if (!board) return DefWindowProcW(hwnd, message, wParam, lParam);
			if (message == WM_NCDESTROY)
			{
				SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
				if ((board->open && GetCursor() == board->open) || (board->grab && GetCursor() == board->grab))
					SetCursor(LoadCursorW(nullptr, IDC_ARROW));
				if (board->open) DestroyCursor(board->open);
				if (board->grab) DestroyCursor(board->grab);
				board->Notify(board->machine.Finish(board->closeTransaction, true));
				const auto forward = board->spec->windowProc;
				*board = {};
				return (forward ? forward : DefWindowProcW)(hwnd, message, wParam, lParam);
			}
			try { return board->Dispatch(hwnd, message, wParam, lParam); }
			catch (...) { return message == WM_CREATE ? -1 : 0; }
		}
	}
}
