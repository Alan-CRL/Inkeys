module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.SpeedEraser.h"
#include "../../../../Tests/support/Record.h"
#include "Draw3.RtsStartup.h"
#include "Draw3.DiagnosticOutput.h"
#include "Draw3.MouseInput.h"
#include "../../../IdtStart.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <optional>
#include <vector>
#include <windows.h>

module Inkeys.Drawing.Draw3.contact_measurement;

import Inkeys.Drawing.Draw3.contact_input;
import Inkeys.Drawing.Draw3.realtime_stylus;
import Inkeys.Drawing.Draw3.window_control;

namespace Inkeys::Drawing::Draw3
{
	namespace
	{
		const char* BackendName(HostInputMode mode) noexcept
		{
			switch (mode)
			{
			case HostInputMode::RtsExtended: return "RtsExtended";
			case HostInputMode::RtsBasicXY: return "RtsBasicXY";
			case HostInputMode::Pointer: return "Pointer";
			case HostInputMode::Win32Mouse: return "Win32Mouse";
			default: return "Disabled";
			}
		}

		// 单个指针的客户区消息；非客户区、激活、滚轮与路由消息留给宿主。
		bool PointerContactMessage(UINT message) noexcept
		{
			return message == WM_POINTERUPDATE || message == WM_POINTERDOWN || message == WM_POINTERUP ||
				message == WM_POINTERENTER || message == WM_POINTERLEAVE || message == WM_POINTERCAPTURECHANGED;
		}

		bool PointerDeviceMessage(UINT message) noexcept
		{
			return message == WM_POINTERDEVICECHANGE || message == WM_POINTERDEVICEINRANGE ||
				message == WM_POINTERDEVICEOUTOFRANGE;
		}

		// 鼠标类型的指针交给宿主（系统提升为鼠标消息）；查询失败返回 PT_POINTER，按非鼠标处理。
		POINTER_INPUT_TYPE QueryPointerType(UINT32 pointerId) noexcept
		{
			using GetPointerTypeFn = BOOL(WINAPI*)(UINT32, POINTER_INPUT_TYPE*);
			static const auto getPointerType = reinterpret_cast<GetPointerTypeFn>(
				GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetPointerType"));
			POINTER_INPUT_TYPE type = PT_POINTER;
			if (!getPointerType || !getPointerType(pointerId, &type)) return PT_POINTER;
			return type;
		}

		bool MouseInputMessage(UINT message) noexcept
		{
			return message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_RBUTTONDOWN ||
				message == WM_RBUTTONUP || message == WM_MOUSEMOVE;
		}

		// 只借给会话观察、仍由宿主自己处理的通知：输入层据此取消在途接触或刷新设备方向。
		bool InputNotificationMessage(UINT message) noexcept
		{
			return message == WM_CANCELMODE || message == WM_KILLFOCUS || message == WM_CAPTURECHANGED ||
				message == WM_DISPLAYCHANGE;
		}
	}

	struct ContactMeasurementSession::Impl
	{
		ContactInputCoordinator input;
		ContactMeasurementReader reader{ input };
		WindowController window;
		RealTimeStylusInput stylus;
		HWND target = nullptr;
		HostInputMode backend = HostInputMode::Disabled;
		bool includeMouse = false;
		bool attached = false; // 已附着目标窗口；停产未证明前保持为 true，Stop 可重试。
		bool active = false;   // 正在测量。

		void Detach() noexcept
		{
			window.SetInputCoordinator(nullptr);
			window.DetachExternal();
			target = nullptr;
			backend = HostInputMode::Disabled;
			attached = false;
		}
	};

	ContactMeasurementSession::ContactMeasurementSession() : impl_(std::make_unique<Impl>()) {}

	ContactMeasurementSession::~ContactMeasurementSession()
	{
		(void)Stop();
	}

	bool ContactMeasurementSession::Start(HWND target, const ContactMeasurementOptions& options)
	{
		Impl& self = *impl_;
		if (self.attached || !target || !IsWindow(target)) return false;
		// 每次运行都从干净的协调器开始；上一次 Stop 已停生产者并排空。
		self.input.ResetForNextRun();
		if (!self.window.AttachExternal(target)) return false;
		self.window.SetInputCoordinator(&self.input);
		// 测量窗口没有画板选择模式，默认的桌面选择状态会拦截鼠标落下。
		self.window.SetSelectionMode(false);
		self.target = target;
		self.attached = true;
		self.includeMouse = options.includeMouse;
		self.reader.SetRegion(options.region);
		self.reader.SetIncludeMouse(options.includeMouse);
		self.reader.ResetCounters();

		// 与产品画布同一套后端解析与回退顺序；测量会话不启用触控板导航。
		const auto version = GetWindowsVersion();
		const InputPreference resolved = ResolveInputBackend(options.preference, options.largeScreen,
			version.majorVersion, version.minorVersion, version.buildNumber);
		// 上一后端未证明停产时不再尝试下一后端，也不拆除附着（与 Host 的停产前置条件一致）。
		bool stopProven = true;
		self.backend = StartInputBackend(resolved, SupportsPointerInput(version.majorVersion, version.minorVersion),
			[&]
			{
				if (!stopProven) return false;
				if (self.window.StartPointerInput()) return true;
				stopProven &= self.window.StopPointerInput();
				return false;
			}, [&]
			{
				if (!stopProven || !self.stylus.Initialize(target, self.input)) return HostInputMode::Disabled;
				const bool basic = self.stylus.UsesBasicPacketDescription();
				self.stylus.EnableContactPublication();
				return basic ? HostInputMode::RtsBasicXY : HostInputMode::RtsExtended;
			}, [&]
			{
				if (!stopProven) return false;
				if (self.window.SetMouseCompatibilityEnabled(true)) return true;
				stopProven &= self.window.SetMouseCompatibilityEnabled(false);
				return false;
			});
		if (self.backend == HostInputMode::Disabled)
		{
			// 未证明停产时不能拆除窗口附着，保留会话对象等待 Stop 再次尝试。
			if (stopProven) self.Detach();
			DiagnosticOutput::Line(DiagnosticOutput::OutWarn) << "[Draw3.Measure] action=start result=failed hwnd=" <<
				static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(target)) << " resolved=" <<
				InputPreferenceName(resolved) << " stopProven=" << (stopProven ? 1 : 0) << std::endl;
			return false;
		}
		self.active = true;
		DiagnosticOutput::Line() << "[Draw3.Measure] action=start result=ok hwnd=" << static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(target)) <<
			" backend=" << BackendName(self.backend) << " resolved=" << InputPreferenceName(resolved) <<
			" region=" << (options.region ? 1 : 0) << " mouse=" << (options.includeMouse ? 1 : 0) << std::endl;
		return true;
	}

	ContactMeasurementStopReport ContactMeasurementSession::Stop() noexcept
	{
		Impl& self = *impl_;
		ContactMeasurementStopReport report;
		if (!self.attached) return report;
		// 与 Host 停产顺序一致：先关新 Down，再停生产者（在途接触收到 Cancelled），最后排空并回收。
		self.active = false;
		self.input.SetAdmissionBlocked(true);
		const bool mouseStopped = self.window.SetMouseCompatibilityEnabled(false);
		self.stylus.Shutdown();
		const HWND target = self.target;
		const HostInputMode backend = self.backend;
		if (!mouseStopped)
		{
			// 窗口 owner 未确认鼠标/指针生产者停产：协调器仍可能被写入，不能重置或解除附着；保持准入关闭等待重试。
			report.complete = false;
			DiagnosticOutput::Line(DiagnosticOutput::OutWarn) << "[Draw3.Measure] action=stop result=incomplete hwnd=" <<
				static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(target)) << " backend=" << BackendName(backend) << std::endl;
			return report;
		}
		{
			// 生产者均已证明停产：仍处于生产中的接触（包括其它来源发布的）统一关闭为 Cancelled，
			// 各后端排空行为一致；RTS 停止时自己已做过一次，重复调用对已关闭的接触无效果。
			LARGE_INTEGER now{};
			QueryPerformanceCounter(&now);
			self.input.CloseAllProducerContacts(now.QuadPart);
		}
		// 关准入之前已入队、尚未读取的落下在排空时因准入关闭而被丢弃，同样计入丢弃数。
		const std::uint64_t admissionRejectedBefore = self.reader.RejectedByAdmission();
		std::vector<ContactMeasurementSample> drained;
		try { report.drainedSamples = self.reader.Drain(drained); }
		catch (...) {}
		for (const ContactMeasurementSample& sample : drained)
			if (sample.phase == ContactPhase::Cancelled) ++report.cancelledSamples;
		report.discardedContacts = self.reader.DiscardAll() +
			static_cast<std::size_t>(self.reader.RejectedByAdmission() - admissionRejectedBefore);
		self.Detach();
		self.input.SetAdmissionBlocked(false);
		self.input.ResetForNextRun();
		DiagnosticOutput::Line() << "[Draw3.Measure] action=stop hwnd=" << static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(target)) <<
			" backend=" << BackendName(backend) << " drained=" << report.drainedSamples <<
			" discarded=" << report.discardedContacts << " outsideRegion=" << self.reader.RejectedOutsideRegion() <<
			" admissionRejected=" << self.reader.RejectedByAdmission() << std::endl;
		return report;
	}

	void ContactMeasurementSession::Cancel() noexcept
	{
		if (impl_->active) (void)impl_->reader.DiscardAll();
	}

	bool ContactMeasurementSession::Active() const noexcept
	{
		return impl_->active;
	}

	HostInputMode ContactMeasurementSession::Backend() const noexcept
	{
		return impl_->backend;
	}

	void ContactMeasurementSession::SetRegion(std::optional<RECT> region) noexcept
	{
		impl_->reader.SetRegion(region);
	}

	std::size_t ContactMeasurementSession::Drain(std::vector<ContactMeasurementSample>& out)
	{
		return impl_->active ? impl_->reader.Drain(out) : 0;
	}

	bool ContactMeasurementSession::HandleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result)
	{
		Impl& self = *impl_;
		if (!self.attached || window != self.target) return false;
		// 鼠标兼容启停握手必须交给本会话附着的 WindowController（按控制器身份核对），否则 Start/Stop 无法确认。
		if (message == Detail::kMouseInputOwnerMessage)
		{
			if (lParam != reinterpret_cast<LPARAM>(&self.window)) return false;
			result = self.window.HandleExternalMessage(window, message, wParam, lParam);
			return true;
		}
		// 窗口销毁前必须停产并解除附着；宿主随后照常处理 WM_DESTROY。
		if (message == WM_DESTROY)
		{
			(void)Stop();
			return false;
		}
		if (!self.active) return false;
		if (message == WM_DISPLAYCHANGE) NotifyRtsDisplayChanged();
		if (InputNotificationMessage(message) || PointerDeviceMessage(message))
		{
			// 借给输入层取消在途接触或刷新设备；宿主仍按自己的方式处理该消息。
			(void)self.window.HandleExternalMessage(window, message, wParam, lParam);
			return false;
		}
		if (PointerContactMessage(message))
		{
			const POINTER_INPUT_TYPE type = QueryPointerType(GET_POINTERID_WPARAM(wParam));
			if (type == PT_MOUSE) return false;
			result = self.window.HandleExternalMessage(window, message, wParam, lParam);
			// 查不到类型时（例如捕获变化发生在指针结束后）只借给输入层观察，宿主仍自行处理。
			return type == PT_PEN || type == PT_TOUCH;
		}
		// 关闭系统按住/轻拂手势，与产品画布同一策略；测量期间由会话回答。
		if (message == WM_TABLET_QUERYSYSTEMGESTURESTATUS || (self.includeMouse && MouseInputMessage(message)))
		{
			result = self.window.HandleExternalMessage(window, message, wParam, lParam);
			return true;
		}
		return false;
	}

	ContactInputCoordinator* ContactMeasurementSession::CoordinatorForTesting() noexcept
	{
		return &impl_->input;
	}

	namespace
	{
		ContactMeasurementSession* selfTestSession = nullptr;

		LRESULT CALLBACK MeasurementSelfTestWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
		{
			LRESULT result = 0;
			if (selfTestSession && selfTestSession->HandleMessage(window, message, wParam, lParam, result)) return result;
			return DefWindowProcW(window, message, wParam, lParam);
		}

		ContactSnapshot SyntheticSnapshot(ContactPhase phase, float x, float y, float width, float height,
			SpeedEraser::ContactAreaUnits units, SpeedEraser::ContactAreaPath path, float pressure = -1.0f)
		{
			ContactSnapshot snapshot;
			snapshot.phase = phase;
			snapshot.position = { x, y };
			snapshot.contactSize = { width, height };
			snapshot.rawContactSize = { width * 2.0f, height * 2.0f };
			snapshot.contactAreaUnits = units;
			snapshot.contactAreaPath = path;
			snapshot.pressure = pressure;
			snapshot.source.kind = SpeedEraser::SourceKind::Touch;
			LARGE_INTEGER qpc{};
			QueryPerformanceCounter(&qpc);
			snapshot.qpc = qpc.QuadPart;
			return snapshot;
		}
	}

	// 产品自检 --draw3-contact-measurement-test：在不显示的窗口上启动真实测量会话（与产品同一套后端选择），
	// 用合成接触验证样本、缺失值、区域过滤、停止排空与重启；同时证明另一个“产品”协调器收不到任何 Down。
	int RunContactMeasurementSelfTest() noexcept
	{
		int failures = 0;
		const auto check = [&](bool condition, const char* name, std::source_location where = std::source_location::current())
		{
			(void)Inkeys::Testing::Record(condition, name, where);
			if (!condition)
			{
				++failures;
				std::fprintf(stderr, "[Draw3.MeasureTest] FAIL: %s\n", name);
			}
		};
		try
		{
			const HINSTANCE instance = GetModuleHandleW(nullptr);
			WNDCLASSEXW windowClass{ sizeof(windowClass) };
			windowClass.lpfnWndProc = &MeasurementSelfTestWindowProc;
			windowClass.hInstance = instance;
			windowClass.lpszClassName = L"InkeysDraw3MeasureSelfTest";
			const ATOM atom = RegisterClassExW(&windowClass);
			if (!atom && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
			{
				std::fprintf(stderr, "[Draw3.MeasureTest] FAIL: register window class\n");
				return 1;
			}
			// 从不显示的普通窗口；测量不依赖 Draw3 Host、绘制线程或 GPU。
			const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW, windowClass.lpszClassName, L"Inkeys measure self-test",
				WS_POPUP, 0, 0, 320, 240, nullptr, nullptr, instance, nullptr);
			if (!window)
			{
				std::fprintf(stderr, "[Draw3.MeasureTest] FAIL: create hidden window\n");
				return 1;
			}
			// 代表产品画布：另一个窗口上的独立 RTS 实例与协调器，与测量会话同进程并存，整个自检中不得收到任何事件，
			// 测量会话停止也不能连带停掉它。真实叠窗时的系统命中路由仍须实机验证。
			ContactInputCoordinator product;
			RealTimeStylusInput productStylus;
			const HWND productWindow = CreateWindowExW(WS_EX_TOOLWINDOW, windowClass.lpszClassName, L"Inkeys measure product",
				WS_POPUP, 0, 0, 320, 240, nullptr, nullptr, instance, nullptr);
			const bool productRts = productWindow && productStylus.Initialize(productWindow, product);
			if (productRts) productStylus.EnableContactPublication();
			check(productRts, "a product-like RTS instance runs on its own window");
			{
				ContactMeasurementSession session;
				selfTestSession = &session;
				check(session.Start(window), "session starts on a hidden window with the product backend choice");
				check(session.Active() && session.Backend() != HostInputMode::Disabled, "session reports an active backend");
				{
					const auto version = GetWindowsVersion();
					if (ResolveInputBackend(InputPreference::Automatic, false, version.majorVersion, version.minorVersion,
						version.buildNumber) == InputPreference::RealTimeStylus)
						check(IsRtsInput(session.Backend()), "automatic resolution starts the RTS backend it resolved");
				}
				std::fprintf(stderr, "[Draw3.MeasureTest] backend=%s\n", BackendName(session.Backend()));
				ContactInputCoordinator& input = *session.CoordinatorForTesting();
				std::vector<ContactMeasurementSample> samples;
				using Units = SpeedEraser::ContactAreaUnits;
				using Path = SpeedEraser::ContactAreaPath;
				constexpr std::uint32_t kContext = 0x7E57u;

				// 1. 完整接触：Down/Move/Up 携带位置、像素尺寸、路径与原始值。
				check(input.PublishDown(kContext, 1, InputDeviceType::Touch,
					SyntheticSnapshot(ContactPhase::Down, 40, 50, 12, 9, Units::CanvasPixels, Path::PointerFormulaE)), "publish down");
				session.Drain(samples);
				check(samples.size() == 1 && samples[0].phase == ContactPhase::Down && samples[0].ContactSizeValid() &&
					samples[0].contactSize.width == 12.0f && samples[0].position.x == 40.0f &&
					samples[0].contactAreaPath == Path::PointerFormulaE &&
					samples[0].RawUnits() == SpeedEraser::RawContactUnits::HidLogical && !samples[0].pressure,
					"down sample carries position, pixel size, path and missing pressure");
				samples.clear();
				check(input.PublishMove(kContext, 1,
					SyntheticSnapshot(ContactPhase::Move, 44, 52, 13, 10, Units::CanvasPixels, Path::PointerRawFallback)), "publish move");
				session.Drain(samples);
				check(samples.size() == 1 && samples[0].phase == ContactPhase::Move && samples[0].contactSize.height == 10.0f &&
					samples[0].RawUnits() == SpeedEraser::RawContactUnits::Pixels, "move sample reports the latest size and raw units");
				samples.clear();
				session.Drain(samples);
				check(samples.empty(), "unchanged contact produces no duplicate sample");
				check(input.PublishUp(kContext, 1,
					SyntheticSnapshot(ContactPhase::Up, 45, 53, 13, 10, Units::CanvasPixels, Path::PointerRawFallback)), "publish up");
				session.Drain(samples);
				check(samples.size() == 1 && samples[0].phase == ContactPhase::Up, "up sample ends the contact");
				samples.clear();

				// 2. 缺失值：未知尺寸不当作零，换算失败的中间值不外泄，笔压按报告给出。
				auto penDown = SyntheticSnapshot(ContactPhase::Down, 60, 60, -1, -1, Units::Missing, Path::Unknown, 0.5f);
				penDown.isInvertedCursor = true;
				check(input.PublishDown(kContext, 2, InputDeviceType::Pen, penDown), "publish inverted pen down");
				check(input.PublishUp(kContext, 2,
					SyntheticSnapshot(ContactPhase::Up, 61, 61, 7, 7, Units::OutsideMetrics, Path::RtsPacket, 0.25f)), "publish pen up");
				session.Drain(samples);
				check(samples.size() == 2 && !samples[0].ContactSizeValid() && samples[0].contactSize.width < 0.0f &&
					samples[0].isInvertedCursor && samples[0].pressure && *samples[0].pressure == 0.5f &&
					!samples[1].ContactSizeValid() && samples[1].contactSize.width < 0.0f &&
					samples[1].contactAreaUnits == Units::OutsideMetrics,
					"missing and unconvertible sizes stay unknown while pressure is reported");
				samples.clear();

				// 3. 区域过滤：区外落下的接触直到终态都不产生样本。
				session.SetRegion(RECT{ 0, 0, 100, 100 });
				check(input.PublishDown(kContext, 3, InputDeviceType::Touch,
					SyntheticSnapshot(ContactPhase::Down, 150, 20, 10, 10, Units::CanvasPixels, Path::RtsPacket)), "publish outside down");
				session.Drain(samples);
				check(input.PublishUp(kContext, 3,
					SyntheticSnapshot(ContactPhase::Up, 50, 20, 10, 10, Units::CanvasPixels, Path::RtsPacket)), "publish outside up");
				session.Drain(samples);
				check(samples.empty(), "contacts that land outside the region never produce samples");
				session.SetRegion(std::nullopt);

				// 4. 取消：尚未读取的落下与已读取的活动接触都丢弃到终态，之后的新接触照常测量。
				check(input.PublishDown(kContext, 4, InputDeviceType::Touch,
					SyntheticSnapshot(ContactPhase::Down, 10, 10, 8, 8, Units::CanvasPixels, Path::RtsPacket)), "publish unread down");
				session.Cancel();
				session.Drain(samples);
				check(samples.empty(), "cancel discards a down that was never read");
				check(input.PublishUp(kContext, 4,
					SyntheticSnapshot(ContactPhase::Up, 10, 10, 8, 8, Units::CanvasPixels, Path::RtsPacket)), "publish unread up");
				check(input.PublishDown(kContext, 7, InputDeviceType::Touch,
					SyntheticSnapshot(ContactPhase::Down, 11, 11, 8, 8, Units::CanvasPixels, Path::RtsPacket)), "publish read down");
				session.Drain(samples);
				check(samples.size() == 1, "read down is measured before cancel");
				session.Cancel();
				samples.clear();
				check(input.PublishUp(kContext, 7,
					SyntheticSnapshot(ContactPhase::Up, 11, 11, 8, 8, Units::CanvasPixels, Path::RtsPacket)), "publish after cancel");
				session.Drain(samples);
				check(samples.empty(), "cancelled contacts produce nothing more");
				check(input.PublishDown(kContext, 8, InputDeviceType::Touch,
					SyntheticSnapshot(ContactPhase::Down, 12, 12, 8, 8, Units::CanvasPixels, Path::RtsPacket)) &&
					input.PublishUp(kContext, 8,
					SyntheticSnapshot(ContactPhase::Up, 12, 12, 8, 8, Units::CanvasPixels, Path::RtsPacket)), "publish after cancel window");
				session.Drain(samples);
				check(samples.size() == 2, "new contacts are measured after cancel");
				samples.clear();

				// 5. 停止排空：在途接触由生产者关闭为 Cancelled，排空后不留活动接触。
				check(input.PublishDown(kContext, 5, InputDeviceType::Touch,
					SyntheticSnapshot(ContactPhase::Down, 20, 20, 8, 8, Units::CanvasPixels, Path::RtsPacket)), "publish in-flight down");
				session.Drain(samples);
				samples.clear();
				const auto report = session.Stop();
				check(!session.Active() && report.complete && report.drainedSamples == 1 && report.cancelledSamples == 1 &&
					report.discardedContacts == 0, "stop cancels and drains the in-flight contact");
				// 停止时尚未读取的在途落下：不输出样本，计入丢弃数，同样被关闭到终态。
				check(session.Start(window), "session restarts for the unread stop case");
				check(input.PublishDown(kContext, 9, InputDeviceType::Touch,
					SyntheticSnapshot(ContactPhase::Down, 25, 25, 8, 8, Units::CanvasPixels, Path::RtsPacket)), "publish unread in-flight down");
				const auto unreadReport = session.Stop();
				check(unreadReport.complete && unreadReport.drainedSamples == 0 && unreadReport.discardedContacts == 1,
					"stop discards an unread in-flight contact");
				session.Drain(samples);
				check(samples.empty(), "a stopped session yields nothing");

				// 6. 重启：同一会话对象可再次启动并停止。
				check(session.Start(window), "session restarts after stop");
				check(input.PublishDown(kContext, 6, InputDeviceType::Touch,
					SyntheticSnapshot(ContactPhase::Down, 30, 30, 8, 8, Units::CanvasPixels, Path::RtsPacket)), "publish after restart");
				session.Drain(samples);
				check(samples.size() == 1 && samples[0].phase == ContactPhase::Down, "restarted session measures again");
				(void)session.Stop();
				selfTestSession = nullptr;
			}
			// WM_POINTER 后端：系统支持时同样能启动，停止时在途接触同样关闭为 Cancelled 并排空。
			{
				ContactMeasurementSession session;
				selfTestSession = &session;
				ContactMeasurementOptions options;
				options.preference = InputPreference::Pointer;
				const auto version = GetWindowsVersion();
				if (SupportsPointerInput(version.majorVersion, version.minorVersion))
				{
					check(session.Start(window, options) && session.Backend() == HostInputMode::Pointer,
						"pointer preference starts the WM_POINTER backend");
					ContactInputCoordinator& input = *session.CoordinatorForTesting();
					std::vector<ContactMeasurementSample> samples;
					check(input.PublishDown(0x7E58u, 1, InputDeviceType::Touch,
						SyntheticSnapshot(ContactPhase::Down, 20, 20, 8, 8, SpeedEraser::ContactAreaUnits::CanvasPixels,
							SpeedEraser::ContactAreaPath::PointerFormulaE)), "publish pointer in-flight down");
					session.Drain(samples);
					const auto report = session.Stop();
					check(samples.size() == 1 && report.drainedSamples == 1 && report.cancelledSamples == 1 &&
						report.discardedContacts == 0, "pointer backend stop cancels and drains the in-flight contact");
				}
				selfTestSession = nullptr;
			}
			check(!productRts || productStylus.IsInitialized(), "stopping measurement sessions leaves the product RTS running");
			productStylus.Shutdown();
			ContactRecord* leaked = nullptr;
			check(!product.TryDequeue(leaked), "the product coordinator never receives a contact from the measurement session");
			if (productWindow) DestroyWindow(productWindow);
			DestroyWindow(window);
			UnregisterClassW(windowClass.lpszClassName, instance);
		}
		catch (const std::exception& error)
		{
			selfTestSession = nullptr;
			std::fprintf(stderr, "[Draw3.MeasureTest] FAIL: exception %s\n", error.what());
			return 1;
		}
		std::fprintf(stderr, "[Draw3.MeasureTest] failures=%d\n", failures);
		return failures == 0 ? 0 : 1;
	}
}
