module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.DiagnosticOutput.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <cstdio>
#include <limits>
#include <mutex>
#include <new>
#include <memory>
#include <vector>
#include "Draw3.SpeedEraser.h"
#include "Draw3.RtsStartup.h"
#include "Draw3.PenButtons.h"
#include "../../Input/ShortcutBindings.h"
#include "../../Helper/FailedCleanupDeadline.h"
#include <windows.h>
#include <RTSCOM.h>
#include <RTSCOM_i.c>
#include <tchar.h>
#if defined(DRAW3_TESTING)
#include <thread>
#endif
#include <tpcshrd.h>
#include <wrl/client.h>

module Inkeys.Drawing.Draw3.realtime_stylus;

import Inkeys.Drawing.Draw3.diagnostics;
import Inkeys.Drawing.Draw3.ink_prediction;

namespace Inkeys::Drawing::Draw3
{
	namespace
	{
		constexpr size_t kContextDecoderCapacity = 32;
		constexpr size_t kActiveBindingSlotsPerBlock = 32;
		constexpr size_t kMaximumActiveBindingCapacity = 4096;
		constexpr uint32_t kRtsStateWriterBit = UINT32_C(0x80000000);
		constexpr uint32_t kRtsStateReaderMask = kRtsStateWriterBit - 1u;
		static_assert(std::atomic<uint32_t>::is_always_lock_free,
			"RTS state gate requires lock-free 32-bit atomics");
		constexpr ULONG kMaximumPacketPropertyCount = 256;
		constexpr float kUnknownStylusValue = -1.0f;
		constexpr float kPi = 3.14159265358979323846f;
		// 触摸宽高换算需要屏幕相对原生方向。显示修订号是进程级的（显示变化影响所有实例），
		// 由窗口线程的 WM_DISPLAYCHANGE 递增；方向按各 RTS 实例自己绑定的窗口判定（C3d：允许测量会话另建实例）。
		std::atomic<uint64_t> rtsDisplayRevision = 0;

		// 以 DMDO_DEFAULT 为设备原生方向；旋转 90°/270° 时宽高原值与屏幕轴对调。Win7 可用。
		bool DisplayPortraitRelativeToNative(HWND window) noexcept
		{
			const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
			MONITORINFOEXW info = {};
			info.cbSize = sizeof(info);
			if (!monitor || !GetMonitorInfoW(monitor, &info)) return false;
			DEVMODEW mode = {};
			mode.dmSize = sizeof(mode);
			if (!EnumDisplaySettingsExW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode, 0) ||
				!(mode.dmFields & DM_DISPLAYORIENTATION)) return false;
			return mode.dmDisplayOrientation == DMDO_90 || mode.dmDisplayOrientation == DMDO_270;
		}
		const std::array<GUID, 9> kExtendedPacketProperties = {
			GUID_PACKETPROPERTY_GUID_X,
			GUID_PACKETPROPERTY_GUID_Y,
			GUID_PACKETPROPERTY_GUID_NORMAL_PRESSURE,
			GUID_PACKETPROPERTY_GUID_X_TILT_ORIENTATION,
			GUID_PACKETPROPERTY_GUID_Y_TILT_ORIENTATION,
			GUID_PACKETPROPERTY_GUID_AZIMUTH_ORIENTATION,
			GUID_PACKETPROPERTY_GUID_ALTITUDE_ORIENTATION,
			GUID_PACKETPROPERTY_GUID_WIDTH,
			GUID_PACKETPROPERTY_GUID_HEIGHT
		};
		const std::array<GUID, 2> kRequiredPacketProperties = {
			GUID_PACKETPROPERTY_GUID_X,
			GUID_PACKETPROPERTY_GUID_Y
		};
		constexpr RealTimeStylusDataInterest kProductionRtsDataInterest =
			static_cast<RealTimeStylusDataInterest>(
				RTSDI_RealTimeStylusEnabled | RTSDI_RealTimeStylusDisabled |
				RTSDI_StylusInRange | RTSDI_StylusOutOfRange | RTSDI_InAirPackets |
				RTSDI_StylusButtonDown | RTSDI_StylusButtonUp |
				RTSDI_StylusDown | RTSDI_Packets | RTSDI_StylusUp |
				RTSDI_TabletAdded | RTSDI_TabletRemoved | RTSDI_UpdateMapping | RTSDI_Error);
		struct PacketPropertyMetadata
		{
			PROPERTY_METRICS metrics = {};
			ULONG index = 0;
			bool present = false;
			GUID guid = {};
		};

		class RtsPacketStateGuard
		{
		public:
			explicit RtsPacketStateGuard(std::atomic<uint32_t>& state) noexcept
				: state_(state)
			{
				uint32_t expected = state_.load(std::memory_order_acquire);
				if ((expected & kRtsStateWriterBit) != 0 ||
					(expected & kRtsStateReaderMask) == kRtsStateReaderMask) return;
				entered_ = state_.compare_exchange_strong(expected, expected + 1u,
					std::memory_order_acquire, std::memory_order_relaxed);
			}

			~RtsPacketStateGuard()
			{
				if (entered_) state_.fetch_sub(1u, std::memory_order_release);
			}

			RtsPacketStateGuard(const RtsPacketStateGuard&) = delete;
			RtsPacketStateGuard& operator=(const RtsPacketStateGuard&) = delete;
			explicit operator bool() const noexcept { return entered_; }

		private:
			std::atomic<uint32_t>& state_;
			bool entered_ = false;
		};

		class RtsStateWriterGuard
		{
		public:
			RtsStateWriterGuard(std::mutex& writerMutex,
				std::atomic<uint32_t>& state) noexcept
				: writerLock_(writerMutex), state_(state)
			{
				state_.fetch_or(kRtsStateWriterBit, std::memory_order_acq_rel);
				while ((state_.load(std::memory_order_acquire) & kRtsStateReaderMask) != 0)
					YieldProcessor();
			}

			~RtsStateWriterGuard()
			{
				state_.store(0u, std::memory_order_release);
			}

			RtsStateWriterGuard(const RtsStateWriterGuard&) = delete;
			RtsStateWriterGuard& operator=(const RtsStateWriterGuard&) = delete;

		private:
			std::unique_lock<std::mutex> writerLock_;
			std::atomic<uint32_t>& state_;
		};

		struct DecodedStylusAngles
		{
			float tilt = kUnknownStylusValue;
			float orientation = kUnknownStylusValue;
		};

		float NormalizePressure(LONG rawValue, const PROPERTY_METRICS& metrics) noexcept
		{
			if (metrics.nLogicalMax <= metrics.nLogicalMin) return kUnknownStylusValue;
			const double range = static_cast<double>(metrics.nLogicalMax) - metrics.nLogicalMin;
			const double normalized = (static_cast<double>(rawValue) - metrics.nLogicalMin) / range;
			return static_cast<float>(std::clamp(normalized, 0.0, 1.0));
		}

		bool DecodeAngle(LONG rawValue, const PROPERTY_METRICS& metrics, float& radians) noexcept
		{
			if (!std::isfinite(metrics.fResolution) || metrics.fResolution <= 0.0f) return false;
			const LONG clampedValue = metrics.nLogicalMax > metrics.nLogicalMin
				? std::clamp(rawValue, metrics.nLogicalMin, metrics.nLogicalMax) : rawValue;
			const float physicalValue = static_cast<float>(clampedValue) / metrics.fResolution;
			if (metrics.Units == PROPERTY_UNITS_DEGREES)
				radians = physicalValue * kPi / 180.0f;
			else if (metrics.Units == PROPERTY_UNITS_RADIANS)
				radians = physicalValue;
			else
				return false;
			return std::isfinite(radians);
		}

		DecodedStylusAngles DecodeStylusAngles(bool hasAzimuthAltitude,
			float azimuth, float altitude, float xTilt, float yTilt) noexcept
		{
			const auto decoded = RtsStartup::DecodeStylusAngles(
				hasAzimuthAltitude, azimuth, altitude, xTilt, yTilt);
			return { decoded.tilt, decoded.orientation };
		}

		SizeF DecodeContactSize(InputDeviceType deviceType, LONG rawWidth, LONG rawHeight,
			float packetScaleX, float packetScaleY) noexcept
		{
			SizeF result;
			if (deviceType != InputDeviceType::Touch || rawWidth <= 0 || rawHeight <= 0 ||
				!std::isfinite(packetScaleX) || !std::isfinite(packetScaleY) ||
				packetScaleX <= 0.0f || packetScaleY <= 0.0f)
				return result;
			const float width = static_cast<float>(rawWidth) * packetScaleX;
			const float height = static_cast<float>(rawHeight) * packetScaleY;
			if (!std::isfinite(width) || !std::isfinite(height) || width <= 0.0f || height <= 0.0f)
				return result;
			result.width = width;
			result.height = height;
			return result;
		}

		int64_t QueryQpc() noexcept
		{
			LARGE_INTEGER value = {};
			QueryPerformanceCounter(&value);
			return value.QuadPart;
		}

		template<bool Enabled>
		class InterruptedStrokeSimulation;

		template<>
		class InterruptedStrokeSimulation<false>
		{
		public:
			explicit InterruptedStrokeSimulation(ContactInputCoordinator&) noexcept {}
			bool PublishDown(uint32_t, uint32_t, InputDeviceType,
				const ContactSnapshot&) noexcept { return false; }
			bool PublishMove(uint32_t, uint32_t,
				const ContactSnapshot&) noexcept { return false; }
			bool PublishUp(uint32_t, uint32_t,
				const ContactSnapshot&) noexcept { return false; }
			void Reset() noexcept {}
		};

		template<>
		class InterruptedStrokeSimulation<true>
		{
			struct ContactState
			{
				bool occupied = false;
				bool dropping = false;
				uint32_t tabletContextId = 0;
				uint32_t physicalContactId = 0;
				uint32_t routedContactId = 0;
				InputDeviceType deviceType = InputDeviceType::Pen;
				int64_t interruptionUpQpc = 0;
				int64_t resumeQpc = 0;
				int64_t nextInterruptionQpc = 0;
				uint32_t requestedDropMilliseconds = 0;
			};

		public:
			explicit InterruptedStrokeSimulation(ContactInputCoordinator& coordinator) noexcept
				: coordinator_(coordinator)
			{
				LARGE_INTEGER frequency = {};
				if (QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0)
					qpcFrequency_ = frequency.QuadPart;
				const uint64_t seed = static_cast<uint64_t>(QueryQpc()) ^
					(static_cast<uint64_t>(GetCurrentThreadId()) << 32);
				randomState_ = static_cast<uint32_t>(seed ^ (seed >> 32));
				if (randomState_ == 0) randomState_ = 0x6d2b79f5u;
				DiagnosticOutput::Line() << "[StrokeReconnectSimulation] enabled=true interval_ms=["
					<< kInterruptedStrokeReconnectSimulationMinimumIntervalMs << ","
					<< kInterruptedStrokeReconnectSimulationMaximumIntervalMs << "] drop_ms=["
					<< kInterruptedStrokeReconnectSimulationMinimumDropMs << ","
					<< kInterruptedStrokeReconnectSimulationMaximumDropMs << "]" << std::endl;
			}

			bool PublishDown(uint32_t tabletContextId, uint32_t contactId,
				InputDeviceType deviceType, const ContactSnapshot& snapshot)
			{
				std::lock_guard lock(mutex_);
				const bool published = coordinator_.PublishDown(
					tabletContextId, contactId, deviceType, snapshot);
				if (!published || qpcFrequency_ <= 0) return published;
				ContactState* state = AcquireState(tabletContextId, contactId);
				if (!state) return published;
				state->routedContactId = contactId;
				state->deviceType = deviceType;
				ScheduleNextInterruption(*state, snapshot.qpc);
				return true;
			}

			bool PublishMove(uint32_t tabletContextId, uint32_t contactId,
				const ContactSnapshot& snapshot) noexcept
			{
				std::lock_guard lock(mutex_);
				ContactState* state = FindState(tabletContextId, contactId);
				if (!state) return coordinator_.PublishMove(tabletContextId, contactId, snapshot);
				if (state->dropping)
				{
					if (snapshot.qpc < state->resumeQpc) return true;
					ContactSnapshot resumedDown = snapshot;
					resumedDown.phase = ContactPhase::Down;
					const uint32_t resumedContactId = NextSyntheticContactId();
					if (!coordinator_.PublishDown(tabletContextId, resumedContactId,
						state->deviceType, resumedDown))
					{
						return false;
					}
					state->routedContactId = resumedContactId;
					state->dropping = false;
					ScheduleNextInterruption(*state, snapshot.qpc);
					return true;
				}

				if (snapshot.qpc >= state->nextInterruptionQpc)
				{
					ContactSnapshot syntheticUp = snapshot;
					syntheticUp.phase = ContactPhase::Up;
					if (coordinator_.PublishUp(tabletContextId,
						state->routedContactId, syntheticUp))
					{
						state->requestedDropMilliseconds = RandomBetween(
							kInterruptedStrokeReconnectSimulationMinimumDropMs,
							kInterruptedStrokeReconnectSimulationMaximumDropMs);
						state->interruptionUpQpc = snapshot.qpc;
						state->resumeQpc = snapshot.qpc +
							MillisecondsToQpc(state->requestedDropMilliseconds);
						state->dropping = true;
						return true;
					}
					ScheduleNextInterruption(*state, snapshot.qpc);
				}
				return coordinator_.PublishMove(tabletContextId,
					state->routedContactId, snapshot);
			}

			bool PublishUp(uint32_t tabletContextId, uint32_t contactId,
				const ContactSnapshot& snapshot) noexcept
			{
				std::lock_guard lock(mutex_);
				ContactState* state = FindState(tabletContextId, contactId);
				if (!state) return coordinator_.PublishUp(tabletContextId, contactId, snapshot);
				bool published = true;
				if (!state->dropping)
					published = coordinator_.PublishUp(
						tabletContextId, state->routedContactId, snapshot);
				*state = {};
				return published;
			}

			void Reset() noexcept
			{
				std::lock_guard lock(mutex_);
				for (ContactState& state : contacts_) state = {};
			}

		private:
			ContactState* FindState(uint32_t tabletContextId, uint32_t physicalContactId) noexcept
			{
				for (ContactState& state : contacts_)
				{
					if (state.occupied && state.tabletContextId == tabletContextId &&
						state.physicalContactId == physicalContactId) return &state;
				}
				return nullptr;
			}

			ContactState* AcquireState(uint32_t tabletContextId, uint32_t physicalContactId) noexcept
			{
				if (ContactState* existing = FindState(tabletContextId, physicalContactId))
				{
					*existing = {};
					existing->occupied = true;
					existing->tabletContextId = tabletContextId;
					existing->physicalContactId = physicalContactId;
					return existing;
				}
				for (ContactState& state : contacts_)
				{
					if (state.occupied) continue;
					state = {};
					state.occupied = true;
					state.tabletContextId = tabletContextId;
					state.physicalContactId = physicalContactId;
					return &state;
				}
				return nullptr;
			}

			uint32_t NextRandom() noexcept
			{
				randomState_ ^= randomState_ << 13;
				randomState_ ^= randomState_ >> 17;
				randomState_ ^= randomState_ << 5;
				return randomState_;
			}

			uint32_t RandomBetween(uint32_t minimum, uint32_t maximum) noexcept
			{
				if (maximum <= minimum) return minimum;
				return minimum + NextRandom() % (maximum - minimum + 1);
			}

			int64_t MillisecondsToQpc(uint32_t milliseconds) const noexcept
			{
				return static_cast<int64_t>(std::max(1.0,
					static_cast<double>(qpcFrequency_) * milliseconds / 1000.0));
			}

			void ScheduleNextInterruption(ContactState& state, int64_t nowQpc) noexcept
			{
				const uint32_t intervalMilliseconds = RandomBetween(
					kInterruptedStrokeReconnectSimulationMinimumIntervalMs,
					kInterruptedStrokeReconnectSimulationMaximumIntervalMs);
				state.nextInterruptionQpc = nowQpc + MillisecondsToQpc(intervalMilliseconds);
			}

			uint32_t NextSyntheticContactId() noexcept
			{
				++syntheticContactSequence_;
				return 0x80000000u | (syntheticContactSequence_ & 0x7fffffffu);
			}

			static constexpr size_t kContactCapacity = 32;
			ContactInputCoordinator& coordinator_;
			std::mutex mutex_;
			std::array<ContactState, kContactCapacity> contacts_ = {};
			int64_t qpcFrequency_ = 0;
			uint32_t randomState_ = 0;
			uint32_t syntheticContactSequence_ = 0;
		};

		using PointerSourceList = std::vector<SpeedEraser::InputSource>;

		std::shared_ptr<const PointerSourceList> ReadPointerSources()
		{
			// 只在 context 构建/映射通知时枚举，Win7 不产生任何现代 API 硬导入。
			const HMODULE user32=GetModuleHandleW(L"user32.dll");
			const auto devices=reinterpret_cast<decltype(&GetPointerDevices)>(GetProcAddress(user32,"GetPointerDevices"));
			const auto cursors=reinterpret_cast<decltype(&GetPointerDeviceCursors)>(GetProcAddress(user32,"GetPointerDeviceCursors"));
			const auto rects=reinterpret_cast<decltype(&GetPointerDeviceRects)>(GetProcAddress(user32,"GetPointerDeviceRects"));
			if(!devices || !cursors || !rects)return {};
			try
			{
				UINT32 count=0;
				if(!devices(&count,nullptr) || count==0 || count>64)return {};
				std::vector<POINTER_DEVICE_INFO> list(count);
				if(!devices(&count,list.data()) || count>list.size())return {};
				// 仅诊断：记录系统全部指针设备（含产品名、monitor），用于核对来源分类依据。
				if(CursorDiagnosticsEnabled())
				{
					for(UINT32 i=0;i<count;++i)
					{
						const auto& info=list[i];
						char product[160]{};
						WideCharToMultiByte(CP_UTF8,0,info.productString,-1,product,static_cast<int>(sizeof(product)-1),nullptr,nullptr);
						RECT dr{},sr{};
						const bool rectOk=rects(info.device,&dr,&sr)!=FALSE;
						UINT32 cursorCount=0;
						cursors(info.device,&cursorCount,nullptr);
						const char* kindName=info.pointerDeviceType==POINTER_DEVICE_TYPE_INTEGRATED_PEN?"IntegratedPen":
							info.pointerDeviceType==POINTER_DEVICE_TYPE_EXTERNAL_PEN?"ExternalPen":
							info.pointerDeviceType==POINTER_DEVICE_TYPE_TOUCH?"Touch":
							info.pointerDeviceType==POINTER_DEVICE_TYPE_TOUCH_PAD?"TouchPad":"Other";
						RecordCursorDiagnostic("pointer-device index=%u type=%u kind=%s monitor=%p device=%p startingCursorId=%lu maxContacts=%u cursors=%u rectOk=%u deviceRect=(%ld,%ld,%ld,%ld) screenRect=(%ld,%ld,%ld,%ld) product=\"%s\"",
							static_cast<unsigned>(i),static_cast<unsigned>(info.pointerDeviceType),kindName,
							reinterpret_cast<void*>(info.monitor),reinterpret_cast<void*>(info.device),
							static_cast<unsigned long>(info.startingCursorId),static_cast<unsigned>(info.maxActiveContacts),
							static_cast<unsigned>(cursorCount),rectOk?1u:0u,
							dr.left,dr.top,dr.right,dr.bottom,sr.left,sr.top,sr.right,sr.bottom,product);
					}
				}
				auto result=std::make_shared<PointerSourceList>();
				for(UINT32 i=0;i<count;++i)
				{
					SpeedEraser::InputSource source;
					switch(list[i].pointerDeviceType)
					{
					case POINTER_DEVICE_TYPE_INTEGRATED_PEN: source.kind=SpeedEraser::SourceKind::IntegratedPen;break;
					case POINTER_DEVICE_TYPE_EXTERNAL_PEN: source.kind=SpeedEraser::SourceKind::ExternalPen;break;
					case POINTER_DEVICE_TYPE_TOUCH: source.kind=SpeedEraser::SourceKind::Touch;break;
					case POINTER_DEVICE_TYPE_TOUCH_PAD: source.kind=SpeedEraser::SourceKind::TouchPad;break;
					default: continue;
					}
					RECT device{},screen{};
					if(rects(list[i].device,&device,&screen) && device.right>device.left && device.bottom>device.top &&
						screen.right>screen.left && screen.bottom>screen.top)
					{
						source.mappedMonitor=reinterpret_cast<uintptr_t>(list[i].monitor);
						source.mappedLeft=screen.left;source.mappedTop=screen.top;
						source.mappedWidth=screen.right-screen.left;source.mappedHeight=screen.bottom-screen.top;
					}
					UINT32 n=0;
					if(!cursors(list[i].device,&n,nullptr) || n>4096 || result->size()+n>4096)return {};
					std::vector<POINTER_DEVICE_CURSOR_INFO> ids(n);
					if(n && (!cursors(list[i].device,&n,ids.data()) || n>ids.size()))return {};
					for(UINT32 j=0;j<n;++j){source.cursorId=ids[j].cursorId;result->push_back(source);}
				}
				std::sort(result->begin(),result->end(),[](const auto& a,const auto& b){return a.cursorId<b.cursorId;});
				return result;
			}
			catch(...){return {};}
		}

		struct RtsContextDecoder
		{
			TABLET_CONTEXT_ID tabletContextId = 0;
			ULONG propertyCount = 0;
			ULONG xIndex = 0;
			ULONG yIndex = 1;
			PacketPropertyMetadata xAxis, yAxis;
			PacketPropertyMetadata pressure;
			PacketPropertyMetadata xTilt;
			PacketPropertyMetadata yTilt;
			PacketPropertyMetadata azimuth;
			PacketPropertyMetadata altitude;
			PacketPropertyMetadata width;
			PacketPropertyMetadata height;
			PacketPropertyMetadata timerTick, serialNumber; // 仅观察当前返回属性，正式采样时钟不变。
			float positionScaleX = 1.0f;
			float positionScaleY = 1.0f;
			float contactScaleX = 1.0f;
			float contactScaleY = 1.0f;
			SpeedEraser::ContactLengthTransform widthTransform, heightTransform;
			bool portrait = false; // 建 decoder 时显示相对原生方向旋转了 90°/270°
			InputDeviceType deviceType = InputDeviceType::Pen;
			uint64_t generation = 0;
			bool modernSourceApi = false, sourceDeviceKnown = false, capabilitiesKnown = false, integrated = false;
			std::shared_ptr<const PointerSourceList> pointerSources;
			bool valid = false;
		};

		SpeedEraser::ContactLengthMetrics LengthMetrics(const PacketPropertyMetadata& property) noexcept
		{
			return {static_cast<uint32_t>(property.metrics.Units),property.metrics.fResolution,
				property.metrics.nLogicalMin,property.metrics.nLogicalMax,property.present};
		}

		void PrepareAreaTransforms(RtsContextDecoder& decoder) noexcept
		{
			// 公式 E（11-26 调查定稿）：HID = raw × C原生X，宽高满量程对应整块屏。
			// 竖屏时 context 的 X/Y、S、C 已随屏幕对调，但宽高原值与属性仍是设备原生方向：
			// 原生宽对应屏幕竖直、原生高对应屏幕水平，原生 X 的 C 即屏幕 Cy。
			if(!decoder.portrait)
			{
				decoder.widthTransform=SpeedEraser::ResolveContactLengthTransform(LengthMetrics(decoder.xAxis),
					LengthMetrics(decoder.width),decoder.positionScaleX,decoder.contactScaleX,decoder.contactScaleX);
				decoder.heightTransform=SpeedEraser::ResolveContactLengthTransform(LengthMetrics(decoder.yAxis),
					LengthMetrics(decoder.height),decoder.positionScaleY,decoder.contactScaleX,decoder.contactScaleY);
			}
			else
			{
				decoder.widthTransform=SpeedEraser::ResolveContactLengthTransform(LengthMetrics(decoder.yAxis),
					LengthMetrics(decoder.width),decoder.positionScaleY,decoder.contactScaleY,decoder.contactScaleY);
				decoder.heightTransform=SpeedEraser::ResolveContactLengthTransform(LengthMetrics(decoder.xAxis),
					LengthMetrics(decoder.height),decoder.positionScaleX,decoder.contactScaleY,decoder.contactScaleX);
			}
			// “触摸面积回报”开关：每次发布 Touch decoder 记一次 context 描述与 E 系数（低频）。
			constexpr DiagnosticOutput::Target contactAreaTarget{ DiagnosticOutput::Stream::Output,
				Inkeys::Log::Channel::ContactArea, Inkeys::Log::Module::Input };
			if(decoder.deviceType!=InputDeviceType::Touch || !Inkeys::Log::ChannelEnabled(Inkeys::Log::Channel::ContactArea))return;
			const auto metric=[](const PacketPropertyMetadata& p){return p.present;};
			DiagnosticOutput::Printf(contactAreaTarget,
				"[ContactArea] rts-context tcid=%u gen=%llu Sx=%.9g Sy=%.9g Cx=%.9g Cy=%.9g portrait=%d "
				"x=[%ld,%ld] y=[%ld,%ld] w=%s[%ld,%ld] h=%s[%ld,%ld] x_unit=%u x_res=%.9g y_unit=%u y_res=%.9g "
				"w_unit=%u w_res=%.9g h_unit=%u h_res=%.9g "
				"e_per_raw_w=%.12g e_per_raw_h=%.12g hid_per_raw=%.9g w_status=%s h_status=%s\n",
				static_cast<unsigned>(decoder.tabletContextId),static_cast<unsigned long long>(decoder.generation),
				decoder.positionScaleX,decoder.positionScaleY,decoder.contactScaleX,decoder.contactScaleY,decoder.portrait?1:0,
				decoder.xAxis.metrics.nLogicalMin,decoder.xAxis.metrics.nLogicalMax,decoder.yAxis.metrics.nLogicalMin,decoder.yAxis.metrics.nLogicalMax,
				metric(decoder.width)?"":"missing",decoder.width.metrics.nLogicalMin,decoder.width.metrics.nLogicalMax,
				metric(decoder.height)?"":"missing",decoder.height.metrics.nLogicalMin,decoder.height.metrics.nLogicalMax,
				static_cast<unsigned>(decoder.xAxis.metrics.Units),decoder.xAxis.metrics.fResolution,
				static_cast<unsigned>(decoder.yAxis.metrics.Units),decoder.yAxis.metrics.fResolution,
				static_cast<unsigned>(decoder.width.metrics.Units),decoder.width.metrics.fResolution,
				static_cast<unsigned>(decoder.height.metrics.Units),decoder.height.metrics.fResolution,
				decoder.widthTransform.spanToCanvas,decoder.heightTransform.spanToCanvas,decoder.widthTransform.hidScale,
				SpeedEraser::ContactAreaUnitsName(decoder.widthTransform.status),SpeedEraser::ContactAreaUnitsName(decoder.heightTransform.status));
		}

		struct RtsActiveContactBinding
		{
			uint32_t tabletContextId = 0;
			uint32_t contactId = 0;
			size_t decoderSlotIndex = 0;
			uint64_t decoderGeneration = 0;
			InputDeviceType deviceType = InputDeviceType::Pen;
			bool occupied = false;
			uint64_t penFeedbackToken = 0;
			int64_t penFeedbackDownQpc = 0;
		};

		enum class RtsBindingInsertResult : uint8_t
		{
			Inserted,
			Duplicate,
			Full
		};

		size_t RoundUpActiveBindingCapacity(size_t requested) noexcept
		{
			requested = std::clamp(requested,
				kActiveBindingSlotsPerBlock, kMaximumActiveBindingCapacity);
			return (requested + kActiveBindingSlotsPerBlock - 1u) /
				kActiveBindingSlotsPerBlock * kActiveBindingSlotsPerBlock;
		}

		size_t ComputeActiveBindingCapacity(int maximumTouches) noexcept
		{
			const size_t nonNegativeTouches = static_cast<size_t>(std::max(0, maximumTouches));
			// 先按最终 4096 槽上限约束输入，避免 32-bit size_t 在乘 2 时回绕。
			constexpr size_t kMaximumRelevantTouches =
				kMaximumActiveBindingCapacity / 2u - 2u;
			const size_t boundedTouches = std::min(nonNegativeTouches, kMaximumRelevantTouches);
			return RoundUpActiveBindingCapacity(2u * (boundedTouches + 2u));
		}

		size_t ComputeDefaultActiveBindingCapacity() noexcept
		{
			return ComputeActiveBindingCapacity(GetSystemMetrics(SM_MAXIMUMTOUCHES));
		}

		size_t HashActiveContactKey(uint32_t tabletContextId, uint32_t contactId) noexcept
		{
			uint64_t value = (static_cast<uint64_t>(tabletContextId) << 32u) |
				static_cast<uint64_t>(contactId);
			value ^= value >> 33u;
			value *= UINT64_C(0xff51afd7ed558ccd);
			value ^= value >> 33u;
			value *= UINT64_C(0xc4ceb9fe1a85ec53);
			value ^= value >> 33u;
			return static_cast<size_t>(value);
		}

		class RtsActiveBindingTable
		{
		public:
			explicit RtsActiveBindingTable(size_t logicalCapacity) noexcept
				: logicalCapacity_(RoundUpActiveBindingCapacity(logicalCapacity))
			{
			}

			const RtsActiveContactBinding* Find(
				uint32_t tabletContextId, uint32_t contactId) const noexcept
			{
				const size_t start = HashActiveContactKey(
					tabletContextId, contactId) % logicalCapacity_;
				size_t index = start;
				for (size_t probe = 0; probe < logicalCapacity_; ++probe)
				{
					const RtsActiveContactBinding& binding = slots_[index];
					if (!binding.occupied) return nullptr;
					if (binding.tabletContextId == tabletContextId &&
						binding.contactId == contactId) return &binding;
					index = NextIndex(index);
				}
				return nullptr;
			}

			void SetPenFeedbackIdentity(uint32_t tabletContextId, uint32_t contactId,
				uint64_t token, int64_t downQpc) noexcept
			{
				const auto* binding = Find(tabletContextId, contactId);
				if (!binding) return;
				auto& stored = slots_[static_cast<size_t>(binding - slots_.data())];
				stored.penFeedbackToken = token; stored.penFeedbackDownQpc = downQpc;
			}
			template<typename Visitor>
			void ForEach(const Visitor& visitor) const noexcept
			{
				for (size_t index = 0; index < logicalCapacity_; ++index)
					if (slots_[index].occupied) visitor(slots_[index]);
			}

			RtsBindingInsertResult Insert(const RtsActiveContactBinding& binding) noexcept
			{
				const RtsBindingInsertResult result = InsertWithoutCount(binding);
				if (result == RtsBindingInsertResult::Inserted)
				{
					++activeBindingCount_;
					if (binding.deviceType == InputDeviceType::Touch)
						++activeTouchBindingCount_;
				}
				return result;
			}

			bool Erase(uint32_t tabletContextId, uint32_t contactId) noexcept
			{
				size_t index = HashActiveContactKey(
					tabletContextId, contactId) % logicalCapacity_;
				for (size_t probe = 0; probe < logicalCapacity_; ++probe)
				{
					RtsActiveContactBinding& binding = slots_[index];
					if (!binding.occupied) return false;
					if (binding.tabletContextId == tabletContextId &&
						binding.contactId == contactId)
					{
						if (binding.deviceType == InputDeviceType::Touch)
							--activeTouchBindingCount_;
						binding = {};
						--activeBindingCount_;
						return RepairClusterAfterErase(NextIndex(index));
					}
					index = NextIndex(index);
				}
				return false;
			}

			void Clear() noexcept
			{
				slots_.fill({});
				activeBindingCount_ = 0;
				activeTouchBindingCount_ = 0;
			}

			size_t LogicalCapacity() const noexcept { return logicalCapacity_; }
			size_t ActiveBindingCount() const noexcept { return activeBindingCount_; }
			size_t ActiveTouchBindingCount() const noexcept { return activeTouchBindingCount_; }

		private:
			size_t NextIndex(size_t index) const noexcept
			{
				const size_t next = index + 1u;
				return next == logicalCapacity_ ? 0u : next;
			}

			RtsBindingInsertResult InsertWithoutCount(
				const RtsActiveContactBinding& source) noexcept
			{
				size_t index = HashActiveContactKey(
					source.tabletContextId, source.contactId) % logicalCapacity_;
				for (size_t probe = 0; probe < logicalCapacity_; ++probe)
				{
					RtsActiveContactBinding& target = slots_[index];
					if (!target.occupied)
					{
						target = source;
						target.occupied = true;
						return RtsBindingInsertResult::Inserted;
					}
					if (target.tabletContextId == source.tabletContextId &&
						target.contactId == source.contactId)
						return RtsBindingInsertResult::Duplicate;
					index = NextIndex(index);
				}
				return RtsBindingInsertResult::Full;
			}

			bool RepairClusterAfterErase(size_t index) noexcept
			{
				const size_t maximumRepairCount = activeBindingCount_;
				for (size_t repaired = 0; repaired < maximumRepairCount; ++repaired)
				{
					RtsActiveContactBinding& source = slots_[index];
					if (!source.occupied) return true;
					const RtsActiveContactBinding displaced = source;
					source = {};
					// cluster 内部搬迁只修复 probe 链，不能重复修改 activeBindingCount_。
					if (InsertWithoutCount(displaced) != RtsBindingInsertResult::Inserted)
						return false;
					index = NextIndex(index);
				}
				// 满表删除前没有 EMPTY terminator；其余 capacity-1 个原槽处理完即修复完成。
				return true;
			}

			std::array<RtsActiveContactBinding, kMaximumActiveBindingCapacity> slots_ = {};
			size_t logicalCapacity_ = kActiveBindingSlotsPerBlock;
			size_t activeBindingCount_ = 0;
			size_t activeTouchBindingCount_ = 0;
		};

		class RtsDecoderCache
		{
		public:
			void Reset() noexcept
			{
				decoders_.fill({});
				sharedPositionScaleX_ = 1.0f;
				sharedPositionScaleY_ = 1.0f;
				sharedPositionScaleValid_ = false;
				lifecycleEnabled_ = false;
				AdvanceGeneration();
			}

			void BeginLifecycle() noexcept
			{
				AdvanceGeneration();
				lifecycleEnabled_ = true;
			}

			bool PublishStaged(const std::array<RtsContextDecoder, kContextDecoderCapacity>& staged,
				size_t stagedCount, float positionScaleX, float positionScaleY) noexcept
			{
				if (!lifecycleEnabled_ || !ValidScale(positionScaleX, positionScaleY) ||
					stagedCount > decoders_.size()) return false;
				decoders_.fill({});
				sharedPositionScaleX_ = positionScaleX;
				sharedPositionScaleY_ = positionScaleY;
				sharedPositionScaleValid_ = true;
				for (size_t index = 0; index < stagedCount; ++index)
				{
					RtsContextDecoder decoder = staged[index];
					decoder.positionScaleX = positionScaleX;
					decoder.positionScaleY = positionScaleY;
					decoder.generation = generation_;
					PrepareAreaTransforms(decoder);
					decoder.valid = true;
					decoders_[index] = decoder;
				}
				return true;
			}

			bool PublishIncremental(const RtsContextDecoder& candidate) noexcept
			{
				if (!lifecycleEnabled_ || !sharedPositionScaleValid_) return false;
				if (FindSlot(candidate.tabletContextId) != kContextDecoderCapacity) return true;
				for (RtsContextDecoder& slot : decoders_)
				{
					if (slot.valid) continue;
					RtsContextDecoder decoder = candidate;
					decoder.positionScaleX = sharedPositionScaleX_;
					decoder.positionScaleY = sharedPositionScaleY_;
					decoder.generation = generation_;
					PrepareAreaTransforms(decoder);
					decoder.valid = true;
					slot = decoder;
					return true;
				}
				return false;
			}

			bool SetSharedPositionScale(float scaleX, float scaleY) noexcept
			{
				if (!lifecycleEnabled_ || !ValidScale(scaleX, scaleY)) return false;
				sharedPositionScaleX_ = scaleX;
				sharedPositionScaleY_ = scaleY;
				sharedPositionScaleValid_ = true;
				return true;
			}

			size_t FindSlot(TABLET_CONTEXT_ID tabletContextId) const noexcept
			{
				for (size_t index = 0; index < decoders_.size(); ++index)
				{
					const RtsContextDecoder& decoder = decoders_[index];
					if (decoder.valid && decoder.tabletContextId == tabletContextId) return index;
				}
				return kContextDecoderCapacity;
			}

			const RtsContextDecoder* DecoderAt(size_t index) const noexcept
			{
				return index < decoders_.size() && decoders_[index].valid
					? &decoders_[index] : nullptr;
			}

			const RtsContextDecoder* Resolve(const RtsActiveContactBinding& binding) const noexcept
			{
				const RtsContextDecoder* decoder = DecoderAt(binding.decoderSlotIndex);
				return decoder && decoder->generation == binding.decoderGeneration &&
					decoder->tabletContextId == binding.tabletContextId ? decoder : nullptr;
			}

			bool SharedPositionScaleValid() const noexcept { return sharedPositionScaleValid_; }
			float SharedPositionScaleX() const noexcept { return sharedPositionScaleX_; }
			float SharedPositionScaleY() const noexcept { return sharedPositionScaleY_; }
			uint64_t Generation() const noexcept { return generation_; }
			bool LifecycleEnabled() const noexcept { return lifecycleEnabled_; }

		private:
			static bool ValidScale(float scaleX, float scaleY) noexcept
			{
				return std::isfinite(scaleX) && std::isfinite(scaleY) &&
					scaleX > 0.0f && scaleY > 0.0f;
			}

			void AdvanceGeneration() noexcept
			{
				++generation_;
				if (generation_ == 0) ++generation_;
			}

			std::array<RtsContextDecoder, kContextDecoderCapacity> decoders_ = {};
			float sharedPositionScaleX_ = 1.0f;
			float sharedPositionScaleY_ = 1.0f;
			uint64_t generation_ = 0;
			bool sharedPositionScaleValid_ = false;
			bool lifecycleEnabled_ = false;
		};

		const RtsContextDecoder* FindCachedContextDecoder(
			const RtsDecoderCache& cache, TABLET_CONTEXT_ID contextId) noexcept
		{
			const size_t slot = cache.FindSlot(contextId);
			return slot == kContextDecoderCapacity ? nullptr : cache.DecoderAt(slot);
		}

		void ClearActiveBindingsAndCloseContacts(RtsActiveBindingTable& activeBindings,
			ContactInputCoordinator& coordinator, int64_t qpc) noexcept
		{
			activeBindings.Clear();
			coordinator.CloseAllProducerContacts(qpc);
		}

		bool PopulateContextDecoderProperties(const PACKET_PROPERTY* properties,
			ULONG propertyCount, RtsContextDecoder& decoder) noexcept
		{
			if (!properties || propertyCount < 2 || propertyCount > kMaximumPacketPropertyCount)
				return false;
			bool hasX = false;
			bool hasY = false;
			const auto captureProperty = [&](PacketPropertyMetadata& target, ULONG index)
				{
					target.metrics = properties[index].PropertyMetrics;
					target.guid = properties[index].guid;
					target.index = index;
					target.present = true;
				};
			for (ULONG index = 0; index < propertyCount; ++index)
			{
				if (IsEqualGUID(properties[index].guid, GUID_PACKETPROPERTY_GUID_X))
				{
					decoder.xIndex = index;
					captureProperty(decoder.xAxis,index);
					hasX = true;
				}
				else if (IsEqualGUID(properties[index].guid, GUID_PACKETPROPERTY_GUID_Y))
				{
					decoder.yIndex = index;
					captureProperty(decoder.yAxis,index);
					hasY = true;
				}
				else if (IsEqualGUID(properties[index].guid, GUID_PACKETPROPERTY_GUID_NORMAL_PRESSURE))
					captureProperty(decoder.pressure, index);
				else if (IsEqualGUID(properties[index].guid, GUID_PACKETPROPERTY_GUID_X_TILT_ORIENTATION))
					captureProperty(decoder.xTilt, index);
				else if (IsEqualGUID(properties[index].guid, GUID_PACKETPROPERTY_GUID_Y_TILT_ORIENTATION))
					captureProperty(decoder.yTilt, index);
				else if (IsEqualGUID(properties[index].guid, GUID_PACKETPROPERTY_GUID_AZIMUTH_ORIENTATION))
					captureProperty(decoder.azimuth, index);
				else if (IsEqualGUID(properties[index].guid, GUID_PACKETPROPERTY_GUID_ALTITUDE_ORIENTATION))
					captureProperty(decoder.altitude, index);
				else if (IsEqualGUID(properties[index].guid, GUID_PACKETPROPERTY_GUID_WIDTH))
					captureProperty(decoder.width, index);
				else if (IsEqualGUID(properties[index].guid, GUID_PACKETPROPERTY_GUID_HEIGHT))
					captureProperty(decoder.height, index);
				else if (IsEqualGUID(properties[index].guid, GUID_PACKETPROPERTY_GUID_TIMER_TICK)) captureProperty(decoder.timerTick, index);
				else if (IsEqualGUID(properties[index].guid, GUID_PACKETPROPERTY_GUID_SERIAL_NUMBER)) captureProperty(decoder.serialNumber, index);
			}
			decoder.propertyCount = propertyCount;
			return hasX && hasY;
		}

		SpeedEraser::InputSource SourceForCursor(const RtsContextDecoder& decoder,uint32_t cursorId) noexcept
		{
			SpeedEraser::InputSource result;
			bool matched=false,ambiguous=false;
			if(decoder.pointerSources)
			{
				const auto& list=*decoder.pointerSources;
				const auto it=std::lower_bound(list.begin(),list.end(),cursorId,
					[](const auto& item,uint32_t id){return item.cursorId<id;});
				matched=it!=list.end() && it->cursorId==cursorId;
				ambiguous=matched && it+1!=list.end() && (it+1)->cursorId==cursorId;
				if(matched && !ambiguous)result=*it;
			}
			result.kind=SpeedEraser::ClassifySource(decoder.sourceDeviceKnown?static_cast<uint32_t>(decoder.deviceType):4u,
				decoder.modernSourceApi,decoder.capabilitiesKnown,decoder.integrated,result.kind,matched,ambiguous,
				matched && !ambiguous && result.mappedWidth>0 && result.mappedMonitor==0);
			result.recognition=ambiguous || (matched && result.kind==SpeedEraser::SourceKind::Unknown)
				? SpeedEraser::SourceRecognition::Conflict
				: matched ? SpeedEraser::SourceRecognition::PointerCursor
				: decoder.capabilitiesKnown && decoder.modernSourceApi ? SpeedEraser::SourceRecognition::RtsCapabilities
				: SpeedEraser::SourceRecognition::Unknown;
			if(result.kind==SpeedEraser::SourceKind::Unknown)result.mappedMonitor=0;
			result.contextId=decoder.tabletContextId;result.cursorId=cursorId;result.generation=decoder.generation;
			return result;
		}

		bool BuildContextDecoder(IRealTimeStylus* source, TABLET_CONTEXT_ID contextId,
			IInkTablet* suppliedTablet, RtsContextDecoder& candidate, HWND attachedWindow)
		{
			if (!source) return false;
			FLOAT contactScaleX = 1.0f;
			FLOAT contactScaleY = 1.0f;
			ULONG propertyCount = 0;
			PACKET_PROPERTY* properties = nullptr;
			const HRESULT packetResult = source->GetPacketDescriptionData(contextId,
				&contactScaleX, &contactScaleY, &propertyCount, &properties);
			if (FAILED(packetResult) || !std::isfinite(contactScaleX) ||
				!std::isfinite(contactScaleY) || contactScaleX <= 0.0f || contactScaleY <= 0.0f)
			{
				CoTaskMemFree(properties);
				return false;
			}

			RtsContextDecoder decoder;
			const bool propertiesValid = PopulateContextDecoderProperties(
				properties, propertyCount, decoder);
			if (propertiesValid && CanvasPanDiagnosticsEnabled())
			{
				// 低频建decoder时只报告实际返回GUID/metrics；未请求/未返回不等于硬件不支持。
				LogCanvasPan("rts-clock-capability context=%u properties=%lu timer-requested=0 timer-reported=%u serial-requested=0 serial-reported=%u clock-validated=0 timestamp=callback-arrival",
					static_cast<unsigned>(contextId), static_cast<unsigned long>(propertyCount), decoder.timerTick.present ? 1u : 0u, decoder.serialNumber.present ? 1u : 0u);
				for (ULONG index = 0; index < propertyCount; ++index)
				{
					const auto& guid = properties[index].guid; const auto& m = properties[index].PropertyMetrics;
					LogCanvasPan("rts-packet-property context=%u index=%lu guid=%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x minimum=%ld maximum=%ld unit=%u resolution=%.9g",
						static_cast<unsigned>(contextId), static_cast<unsigned long>(index), static_cast<unsigned long>(guid.Data1), guid.Data2, guid.Data3,
						guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7],
						m.nLogicalMin, m.nLogicalMax, static_cast<unsigned>(m.Units), static_cast<double>(m.fResolution));
				}
			}
			CoTaskMemFree(properties);
			if (!propertiesValid) return false;

			Microsoft::WRL::ComPtr<IInkTablet> tablet;
			if (suppliedTablet)
				tablet = suppliedTablet;
			else
				source->GetTabletFromTabletContextId(contextId, tablet.ReleaseAndGetAddressOf());
			InputDeviceType deviceType = InputDeviceType::Pen;
			if (tablet)
			{
				Microsoft::WRL::ComPtr<IInkTablet2> tablet2;
				if (SUCCEEDED(tablet.As(&tablet2)))
				{
					TabletDeviceKind kind = TDK_Pen;
					if (SUCCEEDED(tablet2->get_DeviceKind(&kind)))
					{
						decoder.sourceDeviceKnown = true;
						if (kind == TDK_Touch) deviceType = InputDeviceType::Touch;
						else if (kind == TDK_Mouse) deviceType = InputDeviceType::MouseLeft;
					}
				}
			}

			decoder.modernSourceApi=GetProcAddress(GetModuleHandleW(L"user32.dll"),"GetPointerType")!=nullptr;
			if(decoder.modernSourceApi && tablet)
			{
				TabletHardwareCapabilities caps{};
				decoder.capabilitiesKnown=SUCCEEDED(tablet->get_HardwareCapabilities(&caps));
				decoder.integrated=decoder.capabilitiesKnown && (caps & THWC_Integrated)!=0;
				decoder.pointerSources=ReadPointerSources();
			}
			decoder.tabletContextId = contextId;
			decoder.contactScaleX = contactScaleX;
			decoder.contactScaleY = contactScaleY;
			decoder.deviceType = deviceType;
			// 按本实例 put_HWND 绑定的窗口判定方向（插件创建时记录）；产品单实例与原先进程全局窗口一致。
			if (deviceType == InputDeviceType::Touch) decoder.portrait = DisplayPortraitRelativeToNative(attachedWindow);

			candidate = decoder;
			return true;
		}

		bool DecodeSnapshot(const RtsContextDecoder& decoder, ULONG propertyCount,
			const LONG* packet, ContactPhase phase, int64_t qpc,
			ContactSnapshot& snapshot) noexcept
		{
			if (!decoder.valid || !packet || propertyCount != decoder.propertyCount) return false;
			if (decoder.xIndex >= propertyCount || decoder.yIndex >= propertyCount) return false;
			snapshot.position.x = static_cast<float>(packet[decoder.xIndex]) * decoder.positionScaleX;
			snapshot.position.y = static_cast<float>(packet[decoder.yIndex]) * decoder.positionScaleY;
			snapshot.pressure = kUnknownStylusValue;
			snapshot.tilt = kUnknownStylusValue;
			snapshot.orientation = kUnknownStylusValue;
			if (decoder.deviceType == InputDeviceType::Pen)
			{
				if (decoder.pressure.present && decoder.pressure.index < propertyCount)
					snapshot.pressure = NormalizePressure(
						packet[decoder.pressure.index], decoder.pressure.metrics);

				float azimuth = 0.0f;
				float altitude = 0.0f;
				const bool hasAzimuthAltitude = decoder.azimuth.present && decoder.altitude.present &&
					decoder.azimuth.index < propertyCount && decoder.altitude.index < propertyCount &&
					DecodeAngle(packet[decoder.azimuth.index], decoder.azimuth.metrics, azimuth) &&
					DecodeAngle(packet[decoder.altitude.index], decoder.altitude.metrics, altitude);
				float xTilt = 0.0f;
				float yTilt = 0.0f;
				const bool hasXyTilt = decoder.xTilt.present && decoder.yTilt.present &&
					decoder.xTilt.index < propertyCount && decoder.yTilt.index < propertyCount &&
					DecodeAngle(packet[decoder.xTilt.index], decoder.xTilt.metrics, xTilt) &&
					DecodeAngle(packet[decoder.yTilt.index], decoder.yTilt.metrics, yTilt);
				const DecodedStylusAngles angles = DecodeStylusAngles(hasAzimuthAltitude,
					azimuth, altitude, hasXyTilt ? xTilt : NAN, hasXyTilt ? yTilt : NAN);
				snapshot.tilt = angles.tilt;
				snapshot.orientation = angles.orientation;
			}
			snapshot.contactSize = {};
			snapshot.rawContactSize = {};
			snapshot.contactAreaUnits=SpeedEraser::ContactAreaUnits::Missing;
			snapshot.contactAreaPath = SpeedEraser::ContactAreaPath::Unknown;
			if(decoder.width.present && decoder.width.index<propertyCount)
				snapshot.rawContactSize.width=static_cast<float>(packet[decoder.width.index]);
			if(decoder.height.present && decoder.height.index<propertyCount)
				snapshot.rawContactSize.height=static_cast<float>(packet[decoder.height.index]);
			if (decoder.width.present && decoder.height.present &&
				decoder.width.index < propertyCount && decoder.height.index < propertyCount)
			{
				// 原始值来自 RTS 包（任何设备）；只有触摸才换算为画布像素。
				snapshot.contactAreaPath = SpeedEraser::ContactAreaPath::RtsPacket;
				if(decoder.deviceType==InputDeviceType::Touch)
				{
					const auto area=SpeedEraser::ConvertContactArea(snapshot.rawContactSize.width,
						snapshot.rawContactSize.height,decoder.widthTransform,decoder.heightTransform);
					// 竖屏时原生宽落在屏幕竖直方向；输出统一为屏幕水平×竖直，原始值保持原生方向。
					snapshot.contactSize=decoder.portrait?SizeF{area.heightPx,area.widthPx}:SizeF{area.widthPx,area.heightPx};
					snapshot.contactAreaUnits=area.units;
					// “触摸面积回报”：逐包记录原值、还原后的 HID 与公式 E 结果（通道关闭时不格式化）。
					if(Inkeys::Log::ChannelEnabled(Inkeys::Log::Channel::ContactArea))
						DiagnosticOutput::Printf({ DiagnosticOutput::Stream::Output, Inkeys::Log::Channel::ContactArea,
							Inkeys::Log::Module::Input },
							"[ContactArea] rts-sample tcid=%u phase=%u qpc=%lld x=%.1f y=%.1f raw_w=%.0f raw_h=%.0f hid_w=%.1f hid_h=%.1f "
							"portrait=%d w_px=%.3f h_px=%.3f units=%s\n",
							static_cast<unsigned>(decoder.tabletContextId),static_cast<unsigned>(phase),static_cast<long long>(qpc),
							snapshot.position.x,snapshot.position.y,snapshot.rawContactSize.width,snapshot.rawContactSize.height,
							snapshot.rawContactSize.width*decoder.widthTransform.hidScale,
							snapshot.rawContactSize.height*decoder.heightTransform.hidScale,decoder.portrait?1:0,
							snapshot.contactSize.width,snapshot.contactSize.height,SpeedEraser::ContactAreaUnitsName(area.units));
				}
			}
			else
			{
				// 只报了宽或高：已填的原始值仍是 RTS 包原值，换算结果为 Missing。按属性是否存在判断，不看数值正负。
				const bool partial = (decoder.width.present && decoder.width.index < propertyCount) ||
					(decoder.height.present && decoder.height.index < propertyCount);
				if (partial) snapshot.contactAreaPath = SpeedEraser::ContactAreaPath::RtsPacket;
				else if (decoder.deviceType == InputDeviceType::Touch)
					snapshot.contactAreaPath = SpeedEraser::ContactAreaPath::RtsNotReported;
			}
			snapshot.qpc = qpc;
			snapshot.phase = phase;
			return std::isfinite(snapshot.position.x) && std::isfinite(snapshot.position.y);
		}

		void NotifyRtsStylusDownCursor(InputDeviceType deviceType,
			DrawingCursorEventSink* drawingCursorSink) noexcept
		{
			if (drawingCursorSink && deviceType == InputDeviceType::Touch)
				drawingCursorSink->NotifyTouchContactBegin();
		}

		void NotifyRtsTouchContactEnd(InputDeviceType deviceType,
			DrawingCursorEventSink* drawingCursorSink) noexcept
		{
			if (drawingCursorSink && deviceType == InputDeviceType::Touch)
				drawingCursorSink->NotifyTouchContactEnd();
		}

		uint64_t NextPenFeedbackToken() noexcept
		{
			// 整个进程单调，不随 RTS 重建归零；耗尽时只关闭可选反馈凭据。
			static std::atomic<uint64_t> serial = 0;
			uint64_t current = serial.load(std::memory_order_relaxed);
			while (current != (std::numeric_limits<uint64_t>::max)())
				if (serial.compare_exchange_weak(current, current + 1,
					std::memory_order_relaxed, std::memory_order_relaxed)) return current + 1;
			return 0;
		}

		class StylusSyncPlugin final : public IStylusSyncPlugin
		{
		public:
			StylusSyncPlugin(ContactInputCoordinator& coordinator,
				DrawingCursorEventSink* drawingCursorSink, HWND attachedWindow)
				: coordinator_(coordinator), interruptionSimulation_(coordinator),
				drawingCursorSink_(drawingCursorSink), attachedWindow_(attachedWindow),
				activeBindings_(ComputeDefaultActiveBindingCapacity())
			{
				marshalerResult_ = CoCreateFreeThreadedMarshaler(
					static_cast<IUnknown*>(this), freeThreadedMarshaler_.ReleaseAndGetAddressOf());
			}

			void ClosePenFeedbackContacts() noexcept
			{
				RtsStateWriterGuard stateWriter(stateWriterMutex_, stateGate_);
				ResetButtons();
				CancelPenFeedbackContacts();
			}

			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
			{
				if (!object) return E_POINTER;
				*object = nullptr;
				if (iid == __uuidof(IMarshal) && freeThreadedMarshaler_)
					return freeThreadedMarshaler_->QueryInterface(iid, object);
				if (iid == __uuidof(IUnknown) || iid == __uuidof(IStylusPlugin) ||
					iid == __uuidof(IStylusSyncPlugin))
				{
					*object = static_cast<IStylusSyncPlugin*>(this);
					AddRef();
					return S_OK;
				}
				return E_NOINTERFACE;
			}


			bool CopyTouchAreaContexts(const SpeedEraser::InputSource& requested,
				std::array<RtsContextDecoder,kContextDecoderCapacity>& result,size_t& count) noexcept
			{
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback) return false;
				count=0;
				// 只复制已有 context；遇 lifecycle 写入就交给下一次低频诊断，不等待、不查硬件。
				RtsPacketStateGuard access(stateGate_);
				if(!access)return false;
				for(size_t i=0;i<kContextDecoderCapacity;++i)
				{
					const auto* decoder=decoderCache_.DecoderAt(i);
					if(!decoder || decoder->deviceType!=InputDeviceType::Touch)continue;
					if(requested.contextId && (decoder->tabletContextId!=requested.contextId ||
						decoder->generation!=requested.generation))continue;
					result[count++]=*decoder;
				}
				return true;
			}

			HRESULT CallbackGateResult() const noexcept { return callbackGate_.ReadyResult(); }
			void CloseCallbacks() noexcept { callbackGate_.Close(); }
			bool DrainCallbacks() const noexcept { return callbackGate_.WaitUntilDrained(); }
			void EnableContactPublication() noexcept { contactPublication_.Enable(); }

			HRESULT MarshalerResult() const noexcept
			{
				return marshalerResult_;
			}

			ULONG STDMETHODCALLTYPE AddRef() override
			{
				return referenceCount_.fetch_add(1, std::memory_order_relaxed) + 1;
			}

			ULONG STDMETHODCALLTYPE Release() override
			{
				const ULONG count = referenceCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
				if (count == 0) delete this;
				return count;
			}

			HRESULT STDMETHODCALLTYPE RealTimeStylusEnabled(IRealTimeStylus* source,
				ULONG contextCount, const TABLET_CONTEXT_ID* contextIds) override
			{
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback) return S_OK;
				if (!source || (contextCount > 0 && !contextIds)) return E_INVALIDARG;
#if defined(DRAW3_RTS_DIAGNOSTICS)
				RecordCallback("RealTimeStylusEnabled", nullptr, nullptr, contextCount, 0,
					nullptr, nullptr, true, false);
#endif
				RtsStateWriterGuard stateWriter(stateWriterMutex_, stateGate_);
				ResetDecoderLifecycleState(true, "rts-enabled");
				decoderCache_.BeginLifecycle();
				StageAndPublishDecoders(source, contextCount, contextIds);
				// 单个 tablet 暂时无法查询时不让插件进入 Error；InRange/Down 可低频补建。
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE RealTimeStylusDisabled(IRealTimeStylus*,
				ULONG, const TABLET_CONTEXT_ID*) override
			{
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback) return S_OK;
#if defined(DRAW3_RTS_DIAGNOSTICS)
				RecordCallback("RealTimeStylusDisabled", nullptr, nullptr, 0, 0,
					nullptr, nullptr, true, false);
#endif
				RtsStateWriterGuard stateWriter(stateWriterMutex_, stateGate_);
				ResetDecoderLifecycleState(true, "rts-disabled");
				PublishDefaultPenCursor();
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE StylusInRange(IRealTimeStylus* source,
				TABLET_CONTEXT_ID contextId, STYLUS_ID cursorId) override
			{
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback) return S_OK;
				if (source)
				{
					RtsStateWriterGuard stateWriter(stateWriterMutex_, stateGate_);
					// InRange 不含倒转信息；等待首个 InAir/Pointer 包决定普通笔或笔尾。
					const auto* decoder = EnsureContextDecoder(source, contextId, nullptr);
					if (decoder && decoder->deviceType == InputDeviceType::Pen)
						DiscoverButtons(source, cursorId);
				}
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE StylusOutOfRange(IRealTimeStylus*, TABLET_CONTEXT_ID contextId, STYLUS_ID cursorId) override
			{
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback) return S_OK;
#if defined(DRAW3_RTS_DIAGNOSTICS)
				RecordCallback("StylusOutOfRange", nullptr, nullptr, 0, 0,
					nullptr, nullptr, true, false);
#endif
				RtsStateWriterGuard stateWriter(stateWriterMutex_, stateGate_);
				const std::uint32_t cursor = cursorId;
				buttons_.Release(Inkeys::Input::Bindings::PenButton, &cursor);
				const auto* binding = activeBindings_.Find(contextId, cursorId);
				NotifyPenFeedback(binding, PenFeedbackPhase::Cancelled);
				PublishDefaultPenCursor(binding ? binding->penFeedbackToken : 0);
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE StylusDown(IRealTimeStylus* source, const StylusInfo* stylusInfo,
				ULONG propertyCount, LONG* packet, LONG**) override
			{
				// 回调入口时刻：与快照到达时间分列，衡量入口到解码/发布/消费的前段耗时。
				const int64_t entryQpc = CursorDiagnosticsEnabled() ? QueryQpc() : 0;
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback) return S_OK;
				const auto allowContactDown = contactPublication_.CaptureDown();

				// 产品构建不启用旧 RTS 宏；通过有界 Cursor 队列观察真实输入到达与发布。
				RecordInputDiagnostic("Down", "arrival", stylusInfo, nullptr, nullptr, false, 1, propertyCount, 0, entryQpc);
				if (!source || !stylusInfo || !packet)
				{
					RecordInputDiagnostic("Down", "invalid-argument", stylusInfo);
					return E_INVALIDARG;
				}
				RtsStateWriterGuard stateWriter(stateWriterMutex_, stateGate_);
				// 旋转/分辨率变化后系统不及时发 UpdateMapping；没有活动接触时按 UpdateMapping 同一路径重建，
				// 重新取 S、C、宽高属性与屏幕方向。有活动接触时等全部抬起后的下一次落下；
				// 修订只在全量发布成功后确认（见 RebuildCurrentContextDecoders），失败时下一次无活动接触的落下重试。
				if (observedDisplayRevision_ != rtsDisplayRevision.load(std::memory_order_acquire) &&
					activeBindings_.ActiveBindingCount() == 0)
				{
					ResetDecoderLifecycleState(true, "display-change");
					RebuildCurrentContextDecoders(source);
				}
				size_t decoderSlotIndex = kContextDecoderCapacity;
				const RtsContextDecoder* decoder = ResolveContextDecoder(
					source, stylusInfo->tcid, nullptr, decoderSlotIndex);
				if (!decoder)
				{
					RecordInputDiagnostic("Down", "no-decoder", stylusInfo);
					PublishDefaultPenCursor();
#if defined(DRAW3_RTS_DIAGNOSTICS)
					RecordCallback("StylusDown", stylusInfo, nullptr, 1, propertyCount,
						packet, nullptr, false, false);
#endif
					return S_OK;
				}
				// 触控板板面不进入擦屏接触链；它控制的桌面指针仍走原鼠标通道。
				if(SourceForCursor(*decoder,stylusInfo->cid).kind==SpeedEraser::SourceKind::TouchPad)
				{
					RecordInputDiagnostic("Down", "touchpad", stylusInfo, decoder);
					return S_OK;
				}
				// 候选实例只建立 decoder，不保留旧 Down；就绪前按下必须抬起后重新落笔。
				if (!allowContactDown) return S_OK;
				// 设备模态切换不依赖坐标包解码；Win7 也能在 Touch Down 时清掉旧 Mouse Hover。
				NotifyRtsStylusDownCursor(decoder->deviceType, drawingCursorSink_);

				if (const RtsActiveContactBinding* existingBinding =
					activeBindings_.Find(stylusInfo->tcid, stylusInfo->cid))
				{
					const InputDeviceType existingDeviceType = existingBinding->deviceType;
					// duplicate Down 先关闭旧 producer，再修复 cluster 并绑定当前 contact。
					CloseProducerContact(stylusInfo->tcid, stylusInfo->cid, QueryQpc(), "duplicate-down");
					activeBindings_.Erase(stylusInfo->tcid, stylusInfo->cid);
					NotifyRtsTouchContactEnd(existingDeviceType, drawingCursorSink_);
				}
				const RtsActiveContactBinding binding{
					stylusInfo->tcid, stylusInfo->cid, decoderSlotIndex,
					decoder->generation, decoder->deviceType, true };
				if (activeBindings_.Insert(binding) != RtsBindingInsertResult::Inserted)
				{
					RecordInputDiagnostic("Down", "binding-failed", stylusInfo, decoder);
					NotifyRtsTouchContactEnd(decoder->deviceType, drawingCursorSink_);
#if defined(DRAW3_RTS_DIAGNOSTICS)
					RecordCallback("StylusDown", stylusInfo, decoder, 1, propertyCount,
						packet, nullptr, false, false, E_OUTOFMEMORY);
#endif
					return E_OUTOFMEMORY;
				}

				ContactSnapshot snapshot;
				if (!DecodeSnapshot(*decoder, propertyCount, packet,
					ContactPhase::Down, QueryQpc(), snapshot))
				{
					RecordInputDiagnostic("Down", "decode-failed", stylusInfo, decoder,
						nullptr, false, 1, propertyCount);
					activeBindings_.Erase(stylusInfo->tcid, stylusInfo->cid);
					NotifyRtsTouchContactEnd(decoder->deviceType, drawingCursorSink_);
					PublishDefaultPenCursor(); // 解码失败时不能把旧 Hover visual 留在接触位置。
#if defined(DRAW3_RTS_DIAGNOSTICS)
					RecordCallback("StylusDown", stylusInfo, decoder, 1, propertyCount,
						packet, nullptr, false, false);
#endif
					return S_OK;
				}
				snapshot.source = SourceForCursor(*decoder,stylusInfo->cid);
				snapshot.isInvertedCursor = decoder->deviceType == InputDeviceType::Pen &&
					stylusInfo->bIsInvertedCursor != FALSE;
				if (decoder->deviceType == InputDeviceType::Pen && drawingCursorSink_)
				{
					const uint64_t token = NextPenFeedbackToken();
					activeBindings_.SetPenFeedbackIdentity(stylusInfo->tcid, stylusInfo->cid, token, snapshot.qpc);
					NotifyPenFeedback(activeBindings_.Find(stylusInfo->tcid, stylusInfo->cid), PenFeedbackPhase::Down);
				}
				PublishPenCursor(decoder, stylusInfo, true, snapshot);
				InputDeviceType deviceType = decoder->deviceType;
				if (deviceType == InputDeviceType::MouseLeft)
				{
					const bool leftButtonDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
					const bool rightButtonDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
					deviceType = rightButtonDown && !leftButtonDown
						? InputDeviceType::MouseRight : InputDeviceType::MouseLeft;
				}
				const bool published = allowContactDown.PublishDown([&]() noexcept
				{
					if constexpr (kInterruptedStrokeReconnectSimulationEnabled)
						return interruptionSimulation_.PublishDown(
							stylusInfo->tcid, stylusInfo->cid, deviceType, snapshot);
					else
						return coordinator_.PublishDown(
							stylusInfo->tcid, stylusInfo->cid, deviceType, snapshot);
				});
				const int64_t publishQpc = published && CursorDiagnosticsEnabled() ? QueryQpc() : 0;
				if (!published)
				{
					const auto* failedBinding = activeBindings_.Find(stylusInfo->tcid, stylusInfo->cid);
					NotifyPenFeedback(failedBinding, PenFeedbackPhase::Cancelled);
					PublishDefaultPenCursor(failedBinding ? failedBinding->penFeedbackToken : 0);
					activeBindings_.Erase(stylusInfo->tcid, stylusInfo->cid);
					NotifyRtsTouchContactEnd(decoder->deviceType, drawingCursorSink_);
				}
#if defined(DRAW3_RTS_DIAGNOSTICS)
				RecordCallback("StylusDown", stylusInfo, decoder, 1, propertyCount,
					packet, &snapshot, true, published, S_OK, 0, deviceType, true);
#endif
				RecordInputDiagnostic("Down", published ? "published" : "publish-failed",
					stylusInfo, decoder, &snapshot, published, 1, propertyCount, publishQpc, entryQpc);
				return published ? S_OK : E_OUTOFMEMORY;
			}

			HRESULT STDMETHODCALLTYPE StylusUp(IRealTimeStylus*, const StylusInfo* stylusInfo,
				ULONG propertyCount, LONG* packet, LONG**) override
			{
				// 回调入口时刻：与快照到达时间分列，衡量入口到解码/发布/消费的前段耗时。
				const int64_t entryQpc = CursorDiagnosticsEnabled() ? QueryQpc() : 0;
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback) return S_OK;

				RecordInputDiagnostic("Up", "arrival", stylusInfo, nullptr, nullptr, false, 1, propertyCount, 0, entryQpc);
				if (!stylusInfo)
				{
					RecordInputDiagnostic("Up", "invalid-argument", stylusInfo);
					return E_INVALIDARG;
				}
				RtsStateWriterGuard stateWriter(stateWriterMutex_, stateGate_);
				const RtsActiveContactBinding* binding = activeBindings_.Find(
					stylusInfo->tcid, stylusInfo->cid);
				const bool bindingKnown = binding != nullptr;
				const InputDeviceType bindingDeviceType = binding
					? binding->deviceType : InputDeviceType::Pen;
				if (!packet)
				{
					const uint64_t token = binding ? binding->penFeedbackToken : 0;
					const bool published = CloseProducerContact(stylusInfo->tcid, stylusInfo->cid, QueryQpc(), "up-without-packet");
					PublishDefaultPenCursor(token);
					RecordInputDiagnostic("Up", "no-packet-cancel", stylusInfo,
						binding ? decoderCache_.Resolve(*binding) : nullptr, nullptr, published);
					activeBindings_.Erase(stylusInfo->tcid, stylusInfo->cid);
					if (bindingKnown)
						NotifyRtsTouchContactEnd(bindingDeviceType, drawingCursorSink_);
					return S_OK;
				}
				const RtsContextDecoder* decoder = binding ? decoderCache_.Resolve(*binding) : nullptr;
				ContactSnapshot snapshot;
				if (!decoder || !DecodeSnapshot(*decoder, propertyCount, packet,
					ContactPhase::Up, QueryQpc(), snapshot))
				{
					const uint64_t token = binding ? binding->penFeedbackToken : 0;
					// 坏 Up 包不能把 contact 永久留在 Producing；协调器会沿用最后有效位置闭合。
					const bool published = CloseProducerContact(
						stylusInfo->tcid, stylusInfo->cid, QueryQpc(), decoder ? "up-decode-failed" : "up-without-decoder");
					PublishDefaultPenCursor(token);
					RecordInputDiagnostic("Up", decoder ? "decode-failed-cancel" : "no-decoder-cancel",
						stylusInfo, decoder, nullptr, published, 1, propertyCount);
					activeBindings_.Erase(stylusInfo->tcid, stylusInfo->cid);
					if (bindingKnown)
						NotifyRtsTouchContactEnd(bindingDeviceType, drawingCursorSink_);
#if defined(DRAW3_RTS_DIAGNOSTICS)
					RecordCallback("StylusUp", stylusInfo, decoder, 1, propertyCount,
						packet, nullptr, false, published);
#endif
					return S_OK;
				}
				snapshot.source = SourceForCursor(*decoder,stylusInfo->cid);
				snapshot.isInvertedCursor = decoder->deviceType == InputDeviceType::Pen &&
					stylusInfo->bIsInvertedCursor != FALSE;
				if (CanvasPanDiagnosticsEnabled())
					LogCanvasPan("rts-terminal-raw context=%u cursor=%u packet-count=1 properties=%lu x=%ld y=%ld timer-present=%u timer-raw=%ld serial-present=%u serial-raw=%ld arrival-qpc=%lld clock-validated=0",
						static_cast<unsigned>(stylusInfo->tcid), static_cast<unsigned>(stylusInfo->cid), static_cast<unsigned long>(propertyCount),
						packet[decoder->xIndex], packet[decoder->yIndex], decoder->timerTick.present ? 1u : 0u,
						decoder->timerTick.present && decoder->timerTick.index < propertyCount ? packet[decoder->timerTick.index] : 0L,
						decoder->serialNumber.present ? 1u : 0u, decoder->serialNumber.present && decoder->serialNumber.index < propertyCount ? packet[decoder->serialNumber.index] : 0L,
						static_cast<long long>(snapshot.qpc));
				NotifyPenFeedback(binding, PenFeedbackPhase::Up);
				PublishDefaultPenCursor(binding ? binding->penFeedbackToken : 0); // 不清另一笔的新 token。
				bool published = false;
				if constexpr (kInterruptedStrokeReconnectSimulationEnabled)
					published = interruptionSimulation_.PublishUp(
						stylusInfo->tcid, stylusInfo->cid, snapshot);
				else
					published = coordinator_.PublishUp(stylusInfo->tcid, stylusInfo->cid, snapshot);
				const int64_t publishQpc = published && CursorDiagnosticsEnabled() ? QueryQpc() : 0;
				activeBindings_.Erase(stylusInfo->tcid, stylusInfo->cid);
				if (bindingKnown)
					NotifyRtsTouchContactEnd(bindingDeviceType, drawingCursorSink_);
#if defined(DRAW3_RTS_DIAGNOSTICS)
				RecordCallback("StylusUp", stylusInfo, decoder, 1, propertyCount,
					packet, &snapshot, true, published);
#endif
				RecordInputDiagnostic("Up", published ? "published" : "publish-failed",
					stylusInfo, decoder, &snapshot, published, 1, propertyCount, publishQpc, entryQpc);
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE StylusButtonDown(IRealTimeStylus* source, STYLUS_ID cursorId, const GUID* id, POINT*) override
			{
				return HandleButton(source, cursorId, id, true);
			}

			HRESULT STDMETHODCALLTYPE StylusButtonUp(IRealTimeStylus* source, STYLUS_ID cursorId, const GUID* id, POINT*) override
			{
				return HandleButton(source, cursorId, id, false);
			}

			HRESULT STDMETHODCALLTYPE InAirPackets(IRealTimeStylus*,
				const StylusInfo* stylusInfo, ULONG packetCount,
				ULONG packetBufferLength, LONG* packets, ULONG*, LONG**) override
			{
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback) return S_OK;
				if (!stylusInfo || !packets || packetCount == 0 || packetBufferLength < packetCount ||
					packetBufferLength % packetCount != 0) return E_INVALIDARG;
				const ULONG propertyCount = packetBufferLength / packetCount;
				const LONG* lastPacket = packets +
					static_cast<size_t>(packetCount - 1) * propertyCount;
				RtsPacketStateGuard stateAccess(stateGate_);
				const RtsContextDecoder* decoder = stateAccess
					? FindCachedContextDecoder(decoderCache_, stylusInfo->tcid) : nullptr;
				ContactSnapshot snapshot;
				const bool decoded = decoder && DecodeSnapshot(*decoder, propertyCount, lastPacket,
					ContactPhase::Move, QueryQpc(), snapshot);
#if defined(DRAW3_RTS_DIAGNOSTICS)
				RecordCallback("InAirPackets", stylusInfo, decoder, packetCount, propertyCount,
					lastPacket, decoded ? &snapshot : nullptr, decoded, false);
#endif
				if (!decoded) return S_OK;
				snapshot.source = SourceForCursor(*decoder,stylusInfo->cid);
				snapshot.isInvertedCursor = decoder->deviceType == InputDeviceType::Pen &&
					stylusInfo->bIsInvertedCursor != FALSE;
				PublishPenCursor(decoder, stylusInfo, false, snapshot);
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE Packets(IRealTimeStylus*, const StylusInfo* stylusInfo,
				ULONG packetCount, ULONG packetBufferLength, LONG* packets, ULONG*, LONG**) override
			{
				// 回调入口时刻：与快照到达时间分列，衡量入口到解码/发布/消费的前段耗时。
				const int64_t entryQpc = CursorDiagnosticsEnabled() ? QueryQpc() : 0;
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback) return S_OK;

				const bool tracePacket = ShouldRecordInputPacket();
				if (!stylusInfo || !packets || packetCount == 0 || packetBufferLength < packetCount ||
					packetBufferLength % packetCount != 0)
				{
					if (tracePacket) RecordInputDiagnostic("Packets", "invalid-argument", stylusInfo,
						nullptr, nullptr, false, packetCount);
					return E_INVALIDARG;
				}
				const ULONG propertyCount = packetBufferLength / packetCount;
				const LONG* lastPacket = packets + static_cast<size_t>(packetCount - 1) * propertyCount;
				RtsPacketStateGuard stateAccess(stateGate_);
				if (!stateAccess)
				{
					if (tracePacket) RecordInputDiagnostic("Packets", "state-busy", stylusInfo,
						nullptr, nullptr, false, packetCount, propertyCount);
#if defined(DRAW3_RTS_DIAGNOSTICS)
					RecordCallback("Packets", stylusInfo, nullptr, packetCount, propertyCount,
						lastPacket, nullptr, false, false);
#endif
					return S_OK;
				}
				const RtsActiveContactBinding* binding = activeBindings_.Find(
					stylusInfo->tcid, stylusInfo->cid);
				const RtsContextDecoder* decoder = binding ? decoderCache_.Resolve(*binding) : nullptr;
				ContactSnapshot snapshot;
				if (!decoder || !DecodeSnapshot(*decoder, propertyCount, lastPacket,
					ContactPhase::Move, QueryQpc(), snapshot))
				{
					if (tracePacket) RecordInputDiagnostic("Packets", decoder ? "decode-failed" : "no-binding-decoder",
						stylusInfo, decoder, nullptr, false, packetCount, propertyCount);
#if defined(DRAW3_RTS_DIAGNOSTICS)
					RecordCallback("Packets", stylusInfo, decoder, packetCount, propertyCount,
						lastPacket, nullptr, false, false);
#endif
					return S_OK;
				}
				snapshot.source = SourceForCursor(*decoder,stylusInfo->cid);
				snapshot.isInvertedCursor = decoder->deviceType == InputDeviceType::Pen &&
					stylusInfo->bIsInvertedCursor != FALSE;
				bool published = false;
				if constexpr (kInterruptedStrokeReconnectSimulationEnabled)
					published = interruptionSimulation_.PublishMove(
						stylusInfo->tcid, stylusInfo->cid, snapshot);
				else
					published = coordinator_.PublishMove(stylusInfo->tcid, stylusInfo->cid, snapshot);
				const int64_t publishQpc = published && tracePacket ? QueryQpc() : 0;
				PublishPenCursor(decoder, stylusInfo, true, snapshot);
				if (CanvasPanDiagnosticsEnabled() && decoder->deviceType != InputDeviceType::Pen)
					LogCanvasPan("rts-batch context=%u cursor=%u reported=%lu retained=1 published=%u sample-qpc=%lld timestamp=callback-arrival",
						static_cast<unsigned>(stylusInfo->tcid), static_cast<unsigned>(stylusInfo->cid),
						static_cast<unsigned long>(packetCount), published ? 1u : 0u, static_cast<long long>(snapshot.qpc));
#if defined(DRAW3_RTS_DIAGNOSTICS)
				RecordCallback("Packets", stylusInfo, decoder, packetCount, propertyCount,
					lastPacket, &snapshot, true, published);
#endif
				if (tracePacket) RecordInputDiagnostic("Packets", published ? "published" : "publish-failed",
					stylusInfo, decoder, &snapshot, published, packetCount, propertyCount, publishQpc, entryQpc);
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE CustomStylusDataAdded(IRealTimeStylus*, const GUID*,
				ULONG, const BYTE*) override
			{
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE SystemEvent(IRealTimeStylus*, TABLET_CONTEXT_ID, STYLUS_ID,
				SYSTEM_EVENT, SYSTEM_EVENT_DATA) override
			{
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE TabletAdded(IRealTimeStylus* source, IInkTablet* tablet) override
			{
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback) return S_OK;
				if (!source || !tablet) return E_INVALIDARG;
				RtsStateWriterGuard stateWriter(stateWriterMutex_, stateGate_);
				TABLET_CONTEXT_ID contextId = 0;
				const HRESULT result = source->GetTabletContextIdFromTablet(tablet, &contextId);
				bool published = false;
				if (SUCCEEDED(result))
				{
					RtsContextDecoder candidate;
					published = BuildContextDecoder(source, contextId, tablet, candidate, attachedWindow_) &&
						decoderCache_.PublishIncremental(candidate);
				}
				if (!published)
				{
					// 增量查询失败时从空 generation 全量重建，避免新旧 context 混合发布。
					ResetDecoderLifecycleState(true, "tablet-added");
					RebuildCurrentContextDecoders(source);
				}
#if defined(DRAW3_RTS_DIAGNOSTICS)
				RecordCallback("TabletAdded", nullptr, nullptr, 0, 0,
					nullptr, nullptr, published, false, result);
#endif
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE TabletRemoved(IRealTimeStylus* source, LONG) override
			{
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback) return S_OK;
#if defined(DRAW3_RTS_DIAGNOSTICS)
				RecordCallback("TabletRemoved", nullptr, nullptr, 0, 0,
					nullptr, nullptr, true, false);
#endif
				RtsStateWriterGuard stateWriter(stateWriterMutex_, stateGate_);
				PublishDefaultPenCursor();
				ResetDecoderLifecycleState(true, "tablet-removed");
				if (source) RebuildCurrentContextDecoders(source);
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE Error(IRealTimeStylus*, IStylusPlugin*, RealTimeStylusDataInterest dataInterest,
				HRESULT errorCode, LONG_PTR*) override
			{
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback) return S_OK;
#if defined(DRAW3_RTS_DIAGNOSTICS)
				RecordCallback("Error", nullptr, nullptr, 0, 0,
					nullptr, nullptr, false, false, errorCode,
					static_cast<uint32_t>(dataInterest));
#else
				(void)dataInterest;
				(void)errorCode;
#endif
				RtsStateWriterGuard stateWriter(stateWriterMutex_, stateGate_);
				PublishDefaultPenCursor();
				// Error 只终止当前 contact；已发布 decoder lifecycle 仍可继续解码后续输入。
				ResetButtons();
				ResetActiveContactState(true, "rts-error");
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE UpdateMapping(IRealTimeStylus* source) override
			{
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback) return S_OK;
				if (!source) return E_INVALIDARG;
				RtsStateWriterGuard stateWriter(stateWriterMutex_, stateGate_);
				PublishDefaultPenCursor();
				ResetDecoderLifecycleState(true, "update-mapping");
				RebuildCurrentContextDecoders(source);
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE DataInterest(RealTimeStylusDataInterest* interest) override
			{
				if (!interest) return E_POINTER;
				*interest = kProductionRtsDataInterest;
				return S_OK;
			}

		private:
#if defined(DRAW3_RTS_DIAGNOSTICS)
			void RecordCallback(const char* eventName, const StylusInfo* stylusInfo,
				const RtsContextDecoder* decoder, ULONG packetCount, ULONG propertyCount,
				const LONG* packet, const ContactSnapshot* snapshot, bool decoded,
				bool published, HRESULT result = S_OK, uint32_t dataInterest = 0,
				InputDeviceType routedDeviceType = InputDeviceType::Pen,
				bool overrideDeviceType = false) noexcept
			{
				RtsCallbackTrace trace;
				trace.eventName = eventName;
				trace.qpc = snapshot ? snapshot->qpc : QueryQpc();
				trace.threadId = GetCurrentThreadId();
				trace.tabletContextId = stylusInfo ? stylusInfo->tcid : 0;
				trace.contactId = stylusInfo ? stylusInfo->cid : 0;
				trace.deviceType = static_cast<uint32_t>(overrideDeviceType || !decoder
					? routedDeviceType : decoder->deviceType);
				trace.packetCount = packetCount;
				trace.propertyCount = propertyCount;
				trace.decoded = decoded;
				trace.published = published;
				trace.result = result;
				trace.dataInterest = dataInterest;
				if (snapshot)
				{
					trace.decodedX = snapshot->position.x;
					trace.decodedY = snapshot->position.y;
				}
				if (decoder && packet && decoder->xIndex < propertyCount &&
					decoder->yIndex < propertyCount)
				{
					trace.hasRawPosition = true;
					trace.rawX = packet[decoder->xIndex];
					trace.rawY = packet[decoder->yIndex];
				}
				RecordRtsCallback(trace);
			}
#endif

			void RecordInputDiagnostic(const char* event, const char* reason,
				const StylusInfo* stylusInfo, const RtsContextDecoder* decoder = nullptr,
				const ContactSnapshot* snapshot = nullptr, bool published = false,
				ULONG packetCount = 1, ULONG propertyCount = 0, int64_t publishQpc = 0, int64_t entryQpc = 0) noexcept
			{
				if (!CursorDiagnosticsEnabled()) return;
				RecordCursorDiagnostic("rts-input event=%s reason=%s tcid=%u cid=%u deviceKnown=%u device=%u decoded=%u published=%u packets=%u properties=%u x=%.1f y=%.1f entry-qpc=%lld arrival-qpc=%lld publish-qpc=%lld",
					event, reason, stylusInfo ? static_cast<unsigned>(stylusInfo->tcid) : 0u,
					stylusInfo ? static_cast<unsigned>(stylusInfo->cid) : 0u,
					decoder ? 1u : 0u, decoder ? static_cast<unsigned>(decoder->deviceType) : 0u,
					snapshot ? 1u : 0u, published ? 1u : 0u,
					static_cast<unsigned>(packetCount), static_cast<unsigned>(propertyCount),
					snapshot ? snapshot->position.x : 0.0f, snapshot ? snapshot->position.y : 0.0f,
					static_cast<long long>(entryQpc), static_cast<long long>(snapshot ? snapshot->qpc : 0),
					static_cast<long long>(publishQpc));
			}

			bool ShouldRecordInputPacket() noexcept
			{
				if (!CursorDiagnosticsEnabled()) return false;
				// Packets 可并发读取；诊断每秒仅抢占一次，不等待、不改变输入 gate。
				const ULONGLONG tick = GetTickCount64();
				ULONGLONG previous = lastInputPacketDiagnosticTick_.load(std::memory_order_relaxed);
				return (previous == 0 || (tick >= previous && tick - previous >= 1000)) &&
					lastInputPacketDiagnosticTick_.compare_exchange_strong(
						previous, tick, std::memory_order_relaxed);
			}

			// 笔来源判定的输入与结果；仅在这些值变化时记录，不随逐包刷屏。
			void RecordPenSourceDiagnostic(const RtsContextDecoder& decoder,
				const StylusInfo& stylusInfo, const SpeedEraser::InputSource& source,
				bool inverted) noexcept
			{
				if (!CursorDiagnosticsEnabled()) return;
				size_t pointerSourceCount = 0, pointerMatchCount = 0;
				SpeedEraser::SourceKind pointerRaw = SpeedEraser::SourceKind::Unknown;
				if (decoder.pointerSources)
				{
					const auto& list = *decoder.pointerSources;
					pointerSourceCount = list.size();
					for (const auto& item : list)
						if (item.cursorId == stylusInfo.cid)
						{
							if (pointerMatchCount++ == 0) pointerRaw = item.kind;
						}
				}
				uint64_t key = 1469598103934665603ull;
				const auto mix = [&key](uint64_t value) noexcept { key = (key ^ value) * 1099511628211ull; };
				mix(stylusInfo.tcid); mix(stylusInfo.cid); mix(decoder.generation);
				mix(static_cast<uint64_t>(source.kind)); mix(static_cast<uint64_t>(source.recognition));
				mix(static_cast<uint64_t>(pointerRaw)); mix(pointerMatchCount); mix(pointerSourceCount);
				mix((decoder.sourceDeviceKnown ? 1u : 0u) | (decoder.capabilitiesKnown ? 2u : 0u) |
					(decoder.integrated ? 4u : 0u) | (decoder.modernSourceApi ? 8u : 0u) | (inverted ? 16u : 0u));
				if (lastPenSourceDiagnosticKey_.exchange(key, std::memory_order_relaxed) == key) return;
				RecordCursorDiagnostic("pen-source tcid=%u cid=%u gen=%llu source=%s recognition=%u deviceKnown=%u capsKnown=%u integrated=%u modernApi=%u pointerSources=%zu pointerMatches=%zu pointerRaw=%s inverted=%u mappedMonitor=%p mappedRect=(%d,%d,%d,%d)",
					static_cast<unsigned>(stylusInfo.tcid), static_cast<unsigned>(stylusInfo.cid),
					static_cast<unsigned long long>(decoder.generation),
					SpeedEraser::SourceKindName(source.kind), static_cast<unsigned>(source.recognition),
					decoder.sourceDeviceKnown ? 1u : 0u, decoder.capabilitiesKnown ? 1u : 0u,
					decoder.integrated ? 1u : 0u, decoder.modernSourceApi ? 1u : 0u,
					pointerSourceCount, pointerMatchCount, SpeedEraser::SourceKindName(pointerRaw),
					inverted ? 1u : 0u, reinterpret_cast<void*>(source.mappedMonitor),
					source.mappedLeft, source.mappedTop, source.mappedWidth, source.mappedHeight);
			}

			void PublishPenCursor(const RtsContextDecoder* decoder,
				const StylusInfo* stylusInfo, bool inContact,
				const ContactSnapshot& snapshot) noexcept
			{
				if (!drawingCursorSink_ || !decoder || !stylusInfo ||
					decoder->deviceType != InputDeviceType::Pen) return;
				RecordPenSourceDiagnostic(*decoder, *stylusInfo, snapshot.source,
					stylusInfo->bIsInvertedCursor != FALSE);
				DrawingCursorSample sample;
				sample.x = snapshot.position.x;
				sample.y = snapshot.position.y;
				sample.qpc = snapshot.qpc;
				sample.valid = true;
				sample.inverted = stylusInfo->bIsInvertedCursor != FALSE;
				sample.inContact = inContact;
				sample.source = snapshot.source;
				const auto* binding = inContact ? activeBindings_.Find(stylusInfo->tcid, stylusInfo->cid) : nullptr;
				drawingCursorSink_->PublishPenCursorSampleForContact(sample, binding ? binding->penFeedbackToken : 0);
			}

			void NotifyPenFeedback(const RtsActiveContactBinding* binding, PenFeedbackPhase phase) noexcept
			{
				if (!drawingCursorSink_ || !binding || !binding->penFeedbackToken) return;
				drawingCursorSink_->NotifyPenFeedbackContact({ binding->penFeedbackToken,
					binding->tabletContextId, binding->contactId, binding->decoderGeneration,
					binding->penFeedbackDownQpc, phase });
			}

			void CancelPenFeedbackContacts() noexcept
			{
				activeBindings_.ForEach([&](const auto& binding)
					{ NotifyPenFeedback(&binding, PenFeedbackPhase::Cancelled); });
			}

			void PublishDefaultPenCursor(uint64_t token = 0) noexcept
			{
				if (drawingCursorSink_) drawingCursorSink_->ClearPenCursorSampleForContact(token);
			}

			bool CloseProducerContact(uint32_t tabletContextId,
				uint32_t contactId, int64_t qpc, const char* reason) noexcept
			{
				// 问题三诊断：按下中的接触被 RTS 侧取消（整笔不入库），记下原因；取消本身罕见，只在“Draw3 日志”开启时写。
				if (Inkeys::Log::ChannelEnabled(Inkeys::Log::Channel::Draw3))
					DiagnosticOutput::Printf({ DiagnosticOutput::Stream::Output, Inkeys::Log::Channel::Draw3, Inkeys::Log::Module::Input },
						"[Draw3Diag][contact-cancel] source=rts reason=%s tcid=%u cid=%u\n", reason, tabletContextId, contactId);
				NotifyPenFeedback(activeBindings_.Find(tabletContextId, contactId), PenFeedbackPhase::Cancelled);
				ContactSnapshot snapshot;
				snapshot.position = { NAN, NAN };
				snapshot.qpc = qpc;
				snapshot.phase = ContactPhase::Cancelled;
				if constexpr (kInterruptedStrokeReconnectSimulationEnabled)
					return interruptionSimulation_.PublishUp(tabletContextId, contactId, snapshot);
				else
					return coordinator_.PublishCancelled(tabletContextId, contactId, snapshot);
			}

			void ResetActiveContactState(bool closeProducerContacts, const char* reason) noexcept
			{
				// 问题三诊断：整体复位会把仍按下的接触一并取消，记下原因与受影响的接触数。
				if (closeProducerContacts && activeBindings_.ActiveBindingCount() != 0 && Inkeys::Log::ChannelEnabled(Inkeys::Log::Channel::Draw3))
					DiagnosticOutput::Printf({ DiagnosticOutput::Stream::Output, Inkeys::Log::Channel::Draw3, Inkeys::Log::Module::Input },
						"[Draw3Diag][contact-cancel] source=rts reason=%s activeContacts=%zu\n", reason, activeBindings_.ActiveBindingCount());
				CancelPenFeedbackContacts();
				const size_t activeTouchContactCount =
					activeBindings_.ActiveTouchBindingCount();
				if constexpr (kInterruptedStrokeReconnectSimulationEnabled)
					interruptionSimulation_.Reset();
				if (closeProducerContacts)
					ClearActiveBindingsAndCloseContacts(
						activeBindings_, coordinator_, QueryQpc());
				else
					activeBindings_.Clear();
				// Disabled/Error/Tablet reset 都属于 Cancel 终态，逐个平衡 RTS Touch Begin。
				for (size_t index = 0; index < activeTouchContactCount; ++index)
					NotifyRtsTouchContactEnd(InputDeviceType::Touch, drawingCursorSink_);
			}

			void ResetDecoderLifecycleState(bool closeProducerContacts, const char* reason) noexcept
			{
				ResetButtons();
				ResetActiveContactState(closeProducerContacts, reason);
				decoderCache_.Reset();
			}

			bool QueryCurrentContextIds(IRealTimeStylus* source,
				std::array<TABLET_CONTEXT_ID, kContextDecoderCapacity>& contextIds,
				size_t& contextCount) const noexcept
			{
				contextCount = 0;
				if (!source) return false;
				ULONG queriedCount = 0;
				TABLET_CONTEXT_ID* queriedIds = nullptr;
				const HRESULT result = source->GetAllTabletContextIds(&queriedCount, &queriedIds);
				if (FAILED(result) || (queriedCount > 0 && !queriedIds))
				{
					CoTaskMemFree(queriedIds);
					return false;
				}
				if (static_cast<size_t>(queriedCount) > contextIds.size())
				{
					CoTaskMemFree(queriedIds);
					return false;
				}
				contextCount = static_cast<size_t>(queriedCount);
				for (size_t index = 0; index < contextCount; ++index)
					contextIds[index] = queriedIds[index];
				CoTaskMemFree(queriedIds);
				return true;
			}

			bool QueryPositionScaleForContext(IRealTimeStylus* source,
				TABLET_CONTEXT_ID contextId, float& scaleX, float& scaleY) const noexcept
			{
				FLOAT queriedScaleX = 1.0f;
				FLOAT queriedScaleY = 1.0f;
				ULONG propertyCount = 0;
				PACKET_PROPERTY* properties = nullptr;
				const HRESULT result = source->GetPacketDescriptionData(contextId,
					&queriedScaleX, &queriedScaleY, &propertyCount, &properties);
				CoTaskMemFree(properties);
				if (FAILED(result) || !std::isfinite(queriedScaleX) ||
					!std::isfinite(queriedScaleY) || queriedScaleX <= 0.0f || queriedScaleY <= 0.0f)
					return false;
				scaleX = queriedScaleX;
				scaleY = queriedScaleY;
				return true;
			}

			bool QuerySharedPositionScale(IRealTimeStylus* source,
				float& scaleX, float& scaleY) const noexcept
			{
				std::array<TABLET_CONTEXT_ID, kContextDecoderCapacity> contextIds = {};
				size_t contextCount = 0;
				return QueryCurrentContextIds(source, contextIds, contextCount) && contextCount > 0 &&
					QueryPositionScaleForContext(source, contextIds[0], scaleX, scaleY);
			}

			bool BuildStagedDecoders(IRealTimeStylus* source, size_t contextCount,
				const TABLET_CONTEXT_ID* contextIds,
				std::array<RtsContextDecoder, kContextDecoderCapacity>& staged,
				size_t& stagedCount) const
			{
				stagedCount = 0;
				if (!source || (contextCount > 0 && !contextIds)) return false;
				if (contextCount > staged.size()) return false;
				for (size_t contextIndex = 0; contextIndex < contextCount; ++contextIndex)
				{
					bool duplicate = false;
					for (size_t stagedIndex = 0; stagedIndex < stagedCount; ++stagedIndex)
					{
						duplicate = duplicate ||
							staged[stagedIndex].tabletContextId == contextIds[contextIndex];
					}
					if (duplicate) continue;
					RtsContextDecoder candidate;
					if (!BuildContextDecoder(source, contextIds[contextIndex], nullptr, candidate, attachedWindow_))
						return false;
					staged[stagedCount++] = candidate;
				}
				return true;
			}

			bool StageAndPublishDecoders(IRealTimeStylus* source, size_t contextCount,
				const TABLET_CONTEXT_ID* contextIds)
			{
				// 启用时的全量发布同样反映当前显示；成功后确认修订，避免首笔再重建一次。
				const uint64_t displayRevision = rtsDisplayRevision.load(std::memory_order_acquire);
				float positionScaleX = 1.0f;
				float positionScaleY = 1.0f;
				if (!QuerySharedPositionScale(source, positionScaleX, positionScaleY)) return false;
				std::array<RtsContextDecoder, kContextDecoderCapacity> staged = {};
				size_t stagedCount = 0;
				if (!BuildStagedDecoders(source, contextCount, contextIds, staged, stagedCount))
					return false;
				if (!decoderCache_.PublishStaged(staged, stagedCount, positionScaleX, positionScaleY)) return false;
				observedDisplayRevision_ = displayRevision;
				return true;
			}

			bool RebuildCurrentContextDecoders(IRealTimeStylus* source)
			{
				// 所有全量重建入口共用：查询前读取显示修订，发布成功后才确认，避免 Down 再清掉刚发布的有效缓存。
				const uint64_t displayRevision = rtsDisplayRevision.load(std::memory_order_acquire);
				decoderCache_.BeginLifecycle();
				std::array<TABLET_CONTEXT_ID, kContextDecoderCapacity> contextIds = {};
				size_t contextCount = 0;
				if (!QueryCurrentContextIds(source, contextIds, contextCount)) return false;
				if (contextCount == 0)
				{
					observedDisplayRevision_ = displayRevision;
					return true;
				}
				float positionScaleX = 1.0f;
				float positionScaleY = 1.0f;
				if (!QueryPositionScaleForContext(
					source, contextIds[0], positionScaleX, positionScaleY)) return false;
				std::array<RtsContextDecoder, kContextDecoderCapacity> staged = {};
				size_t stagedCount = 0;
				if (!BuildStagedDecoders(
					source, contextCount, contextIds.data(), staged, stagedCount)) return false;
				if (!decoderCache_.PublishStaged(staged, stagedCount, positionScaleX, positionScaleY)) return false;
				observedDisplayRevision_ = displayRevision;
				return true;
			}

			const RtsContextDecoder* EnsureContextDecoder(IRealTimeStylus* source,
				TABLET_CONTEXT_ID contextId, IInkTablet* suppliedTablet)
			{
				const size_t existingSlot = decoderCache_.FindSlot(contextId);
				if (existingSlot != kContextDecoderCapacity)
					return decoderCache_.DecoderAt(existingSlot);
				if (!source || !decoderCache_.LifecycleEnabled()) return nullptr;
				if (!decoderCache_.SharedPositionScaleValid())
				{
					float positionScaleX = 1.0f;
					float positionScaleY = 1.0f;
					if (!QuerySharedPositionScale(source, positionScaleX, positionScaleY) ||
						!decoderCache_.SetSharedPositionScale(positionScaleX, positionScaleY))
						return nullptr;
				}
				RtsContextDecoder candidate;
				if (!BuildContextDecoder(source, contextId, suppliedTablet, candidate, attachedWindow_) ||
					!decoderCache_.PublishIncremental(candidate)) return nullptr;
				const size_t slot = decoderCache_.FindSlot(contextId);
				return slot == kContextDecoderCapacity ? nullptr : decoderCache_.DecoderAt(slot);
			}

			const RtsContextDecoder* ResolveContextDecoder(IRealTimeStylus* source,
				TABLET_CONTEXT_ID contextId, IInkTablet* suppliedTablet,
				size_t& decoderSlotIndex)
			{
				const RtsContextDecoder* decoder = EnsureContextDecoder(
					source, contextId, suppliedTablet);
				decoderSlotIndex = decoder ? decoderCache_.FindSlot(contextId) : kContextDecoderCapacity;
				return decoderSlotIndex == kContextDecoderCapacity ? nullptr : decoder;
			}

			RtsStartup::CallbackGate callbackGate_;
			struct ButtonCursor
			{
				STYLUS_ID id = 0;
				bool known = false;
				PenButtons::Layout layout;
			};
			std::array<ButtonCursor, 16> buttonCursors_{};
			PenButtons::State buttons_;
			bool buttonsAvailable_ = false;

			void ResetButtons() noexcept
			{
				buttons_.Release(Inkeys::Input::Bindings::PenButton);
				buttonCursors_ = {};
				if (buttonsAvailable_) Inkeys::Input::Bindings::PenAvailable(false);
				buttonsAvailable_ = false;
			}

			void ReportButtons() noexcept
			{
				if (!buttonsAvailable_) Inkeys::Input::Bindings::PenAvailable(true);
				buttonsAvailable_ = true;
			}

			const PenButtons::Layout* DiscoverButtons(IRealTimeStylus* source, STYLUS_ID cursorId) noexcept
			{
				// 只在产品画布低频入范围/按钮回调枚举，测量实例和启动试探不发布快捷键。
				if (!drawingCursorSink_ || !contactPublication_.CaptureDown() || !source) return nullptr;
				ButtonCursor* vacant = nullptr;
				for (auto& cursor : buttonCursors_)
				{
					if (cursor.known && cursor.id == cursorId) return &cursor.layout;
					if (!cursor.known && !vacant) vacant = &cursor;
				}
				if (!vacant) return nullptr;
				Microsoft::WRL::ComPtr<IInkCursor> cursor;
				Microsoft::WRL::ComPtr<IInkTablet> tablet;
				Microsoft::WRL::ComPtr<IInkTablet2> tablet2;
				TabletDeviceKind kind{};
				if (FAILED(source->GetStylusForId(cursorId, &cursor)) || !cursor ||
					FAILED(cursor->get_Tablet(&tablet)) || !tablet || FAILED(tablet.As(&tablet2)) ||
					FAILED(tablet2->get_DeviceKind(&kind)) || kind != TDK_Pen) return nullptr;
				Microsoft::WRL::ComPtr<IInkCursorButtons> buttons;
				long count = 0;
				if (SUCCEEDED(cursor->get_Buttons(&buttons)) && buttons && SUCCEEDED(buttons->get_Count(&count)))
				{
					for (long i = 0; i < count && i < 32; ++i)
					{
						VARIANT index{};
						index.vt = VT_I4;
						index.lVal = i;
						Microsoft::WRL::ComPtr<IInkCursorButton> button;
						if (FAILED(buttons->Item(index, &button)) || !button) continue;
						BSTR value = nullptr;
						GUID guid{};
						if (SUCCEEDED(button->get_Id(&value)) && value)
						{
							// 兼容驱动返回的带/不带花括号的 GUID，避免将其他文本交给 COM 解析。
							wchar_t formatted[39] = {};
							const auto length = SysStringLen(value);
							if (length == 36)
							{
								formatted[0] = L'{';
								std::copy_n(value, 36, formatted + 1);
								formatted[37] = L'}';
							}
							else if (length == 38 && value[0] == L'{' && value[37] == L'}')
								std::copy_n(value, 38, formatted);
							if (formatted[0] && SUCCEEDED(CLSIDFromString(formatted, &guid)))
								vacant->layout.Add(guid);
						}
						SysFreeString(value);
					}
				}
				vacant->id = cursorId;
				vacant->known = true;
				if (vacant->layout.count || vacant->layout.hasBarrel) ReportButtons();
				return &vacant->layout;
			}

			HRESULT HandleButton(IRealTimeStylus* source, STYLUS_ID cursorId, const GUID* id, bool down) noexcept
			{
				RtsStartup::CallbackGate::Lease callback(callbackGate_);
				if (!callback || !id || *id == PenButtons::tip || *id == PenButtons::secondaryTip) return S_OK;
				RtsStateWriterGuard stateWriter(stateWriterMutex_, stateGate_);
				if (!drawingCursorSink_ || !contactPublication_.CaptureDown() || !decoderCache_.LifecycleEnabled())
					return S_OK;
				// 标准笔杆 GUID 自身可以识别按键；部分驱动只能提供回调，不能枚举游标按钮。
				const auto* layout = *id == PenButtons::barrel ? nullptr : DiscoverButtons(source, cursorId);
				const auto key = *id == PenButtons::barrel ? 1u : layout ? layout->Key(*id) : 0u;
				if (key && down) ReportButtons();
				buttons_.Set(cursorId, key, down, Inkeys::Input::Bindings::PenButton);
				return S_OK;
			}

			RtsStartup::ContactPublicationGate contactPublication_;
			std::atomic<ULONG> referenceCount_ = 1;
			ContactInputCoordinator& coordinator_;
			[[no_unique_address]] InterruptedStrokeSimulation<
				kInterruptedStrokeReconnectSimulationEnabled> interruptionSimulation_;
			DrawingCursorEventSink* drawingCursorSink_ = nullptr;
			// 本实例 put_HWND 绑定的窗口：触摸宽高的方向按它所在显示器判定。
			HWND attachedWindow_ = nullptr;
			Microsoft::WRL::ComPtr<IUnknown> freeThreadedMarshaler_;
			HRESULT marshalerResult_ = E_UNEXPECTED;
			// lifecycle/Down/Up 串行写普通数组；只有 Packets/InAir 做一次无等待只读尝试。
			std::mutex stateWriterMutex_;
			std::atomic<uint32_t> stateGate_ = 0;
			std::atomic<ULONGLONG> lastInputPacketDiagnosticTick_ = 0;
			std::atomic<uint64_t> lastPenSourceDiagnosticKey_ = 0;
			RtsDecoderCache decoderCache_;
			RtsActiveBindingTable activeBindings_;
			uint64_t observedDisplayRevision_ = 0; // 状态写锁内读写
		};
	}

#if defined(DRAW3_TESTING)
	void NotifyRtsStylusDownCursorForTesting(InputDeviceType deviceType,
		DrawingCursorEventSink* drawingCursorSink) noexcept
	{
		NotifyRtsStylusDownCursor(deviceType, drawingCursorSink);
	}

	void NotifyRtsTouchContactEndForTesting(InputDeviceType deviceType,
		DrawingCursorEventSink* drawingCursorSink) noexcept
	{
		NotifyRtsTouchContactEnd(deviceType, drawingCursorSink);
	}

	float NormalizeRtsPressureForTesting(int32_t rawValue,
		int32_t logicalMin, int32_t logicalMax) noexcept
	{
		PROPERTY_METRICS metrics = {};
		metrics.nLogicalMin = logicalMin;
		metrics.nLogicalMax = logicalMax;
		return NormalizePressure(rawValue, metrics);
	}

	float DecodeRtsAngleForTesting(int32_t rawValue, RtsAngleUnitForTesting unit,
		float resolution) noexcept
	{
		PROPERTY_METRICS metrics = {};
		metrics.nLogicalMin = (std::numeric_limits<LONG>::min)();
		metrics.nLogicalMax = (std::numeric_limits<LONG>::max)();
		metrics.fResolution = resolution;
		if (unit == RtsAngleUnitForTesting::Degrees) metrics.Units = PROPERTY_UNITS_DEGREES;
		else if (unit == RtsAngleUnitForTesting::Radians) metrics.Units = PROPERTY_UNITS_RADIANS;
		else metrics.Units = PROPERTY_UNITS_DEFAULT;
		float radians = kUnknownStylusValue;
		return DecodeAngle(rawValue, metrics, radians) ? radians : kUnknownStylusValue;
	}

	RtsStylusAnglesForTesting DecodeRtsStylusAnglesForTesting(bool hasAzimuthAltitude,
		float azimuth, float altitude, float xTilt, float yTilt) noexcept
	{
		const DecodedStylusAngles decoded = DecodeStylusAngles(
			hasAzimuthAltitude, azimuth, altitude, xTilt, yTilt);
		return { decoded.tilt, decoded.orientation };
	}

	SizeF DecodeRtsContactSizeForTesting(InputDeviceType deviceType,
		int32_t rawWidth, int32_t rawHeight, float packetScaleX, float packetScaleY) noexcept
	{
		return DecodeContactSize(deviceType, rawWidth, rawHeight, packetScaleX, packetScaleY);
	}

	bool RtsContactSizePropertiesRequestedForTesting() noexcept
	{
		bool hasWidth = false;
		bool hasHeight = false;
		for (const GUID& property : kExtendedPacketProperties)
		{
			hasWidth = hasWidth || IsEqualGUID(property, GUID_PACKETPROPERTY_GUID_WIDTH);
			hasHeight = hasHeight || IsEqualGUID(property, GUID_PACKETPROPERTY_GUID_HEIGHT);
		}
		return hasWidth && hasHeight;
	}

	bool RtsPenCursorDataInterestEnabledForTesting() noexcept
	{
		const uint32_t dataInterest = static_cast<uint32_t>(kProductionRtsDataInterest);
		return (dataInterest & static_cast<uint32_t>(RTSDI_StylusInRange)) != 0 &&
			(dataInterest & static_cast<uint32_t>(RTSDI_StylusOutOfRange)) != 0 &&
			(dataInterest & static_cast<uint32_t>(RTSDI_InAirPackets)) != 0;
	}

	bool RtsProductionDataInterestIsExactForTesting() noexcept
	{
		constexpr uint32_t expected =
			RTSDI_RealTimeStylusEnabled | RTSDI_RealTimeStylusDisabled |
			RTSDI_StylusInRange | RTSDI_StylusOutOfRange | RTSDI_InAirPackets |
			RTSDI_StylusButtonDown | RTSDI_StylusButtonUp |
			RTSDI_StylusDown | RTSDI_Packets | RTSDI_StylusUp |
			RTSDI_TabletAdded | RTSDI_TabletRemoved | RTSDI_UpdateMapping | RTSDI_Error;
		const uint32_t actual = static_cast<uint32_t>(kProductionRtsDataInterest);
		return actual == expected && actual != static_cast<uint32_t>(RTSDI_AllData);
	}

	namespace
	{
		const GUID& PropertyGuidForTesting(RtsPacketPropertyForTesting property) noexcept
		{
			switch (property)
			{
			case RtsPacketPropertyForTesting::X: return GUID_PACKETPROPERTY_GUID_X;
			case RtsPacketPropertyForTesting::Y: return GUID_PACKETPROPERTY_GUID_Y;
			case RtsPacketPropertyForTesting::Pressure:
				return GUID_PACKETPROPERTY_GUID_NORMAL_PRESSURE;
			case RtsPacketPropertyForTesting::XTilt:
				return GUID_PACKETPROPERTY_GUID_X_TILT_ORIENTATION;
			case RtsPacketPropertyForTesting::YTilt:
				return GUID_PACKETPROPERTY_GUID_Y_TILT_ORIENTATION;
			case RtsPacketPropertyForTesting::Azimuth:
				return GUID_PACKETPROPERTY_GUID_AZIMUTH_ORIENTATION;
			case RtsPacketPropertyForTesting::Altitude:
				return GUID_PACKETPROPERTY_GUID_ALTITUDE_ORIENTATION;
			case RtsPacketPropertyForTesting::Width: return GUID_PACKETPROPERTY_GUID_WIDTH;
			case RtsPacketPropertyForTesting::Height: return GUID_PACKETPROPERTY_GUID_HEIGHT;
			default: return GUID_NULL;
			}
		}

		RtsContextDecoder MakeTestingDecoder(TABLET_CONTEXT_ID contextId,
			InputDeviceType deviceType = InputDeviceType::Pen) noexcept
		{
			RtsContextDecoder decoder;
			decoder.tabletContextId = contextId;
			decoder.propertyCount = 2;
			decoder.xIndex = 0;
			decoder.yIndex = 1;
			decoder.contactScaleX = 1.0f;
			decoder.contactScaleY = 1.0f;
			decoder.deviceType = deviceType;
			return decoder;
		}

		bool PublishTestingDecoders(RtsDecoderCache& cache,
			const TABLET_CONTEXT_ID* contextIds, size_t contextCount,
			float positionScaleX, float positionScaleY) noexcept
		{
			if (contextCount > kContextDecoderCapacity || (contextCount > 0 && !contextIds))
				return false;
			std::array<RtsContextDecoder, kContextDecoderCapacity> staged = {};
			for (size_t index = 0; index < contextCount; ++index)
				staged[index] = MakeTestingDecoder(contextIds[index]);
			return cache.PublishStaged(staged, contextCount, positionScaleX, positionScaleY);
		}

		RtsActiveContactBinding MakeTestingBinding(uint32_t tabletContextId,
			uint32_t contactId, size_t decoderSlotIndex = 0,
			uint64_t decoderGeneration = 1,
			InputDeviceType deviceType = InputDeviceType::Pen) noexcept
		{
			return { tabletContextId, contactId, decoderSlotIndex,
				decoderGeneration, deviceType, true };
		}

		bool FindCollidingContactIds(size_t logicalCapacity, size_t bucket,
			uint32_t* contactIds, size_t requestedCount) noexcept
		{
			if (logicalCapacity == 0 || bucket >= logicalCapacity ||
				(requestedCount > 0 && !contactIds)) return false;
			size_t found = 0;
			for (uint32_t contactId = 1; contactId != 0 && found < requestedCount; ++contactId)
			{
				if (HashActiveContactKey(17u, contactId) % logicalCapacity == bucket)
					contactIds[found++] = contactId;
			}
			return found == requestedCount;
		}
	}

	RtsDecoderResultForTesting DecodeRtsContextForTesting(
		const RtsPacketPropertyForTesting* properties, size_t propertyCount,
		const int32_t* packet, size_t decodedPropertyCount, InputDeviceType deviceType,
		float positionScaleX, float positionScaleY,
		float contactScaleX, float contactScaleY) noexcept
	{
		RtsDecoderResultForTesting result;
		constexpr size_t kTestingPropertyCapacity = 16;
		if (!properties || !packet || propertyCount > kTestingPropertyCapacity ||
			decodedPropertyCount > kTestingPropertyCapacity) return result;
		std::array<PACKET_PROPERTY, kTestingPropertyCapacity> packetProperties = {};
		std::array<LONG, kTestingPropertyCapacity> packetValues = {};
		for (size_t index = 0; index < propertyCount; ++index)
		{
			packetProperties[index].guid = PropertyGuidForTesting(properties[index]);
			packetProperties[index].PropertyMetrics.nLogicalMin = -36000;
			packetProperties[index].PropertyMetrics.nLogicalMax = 36000;
			packetProperties[index].PropertyMetrics.Units = PROPERTY_UNITS_DEGREES;
			packetProperties[index].PropertyMetrics.fResolution = 100.0f;
			if (properties[index] == RtsPacketPropertyForTesting::Pressure)
			{
				packetProperties[index].PropertyMetrics.nLogicalMin = 0;
				packetProperties[index].PropertyMetrics.nLogicalMax = 4095;
				packetProperties[index].PropertyMetrics.Units = PROPERTY_UNITS_DEFAULT;
				packetProperties[index].PropertyMetrics.fResolution = 1.0f;
			}
			packetValues[index] = static_cast<LONG>(packet[index]);
		}
		RtsContextDecoder decoder;
		result.parsed = PopulateContextDecoderProperties(packetProperties.data(),
			static_cast<ULONG>(propertyCount), decoder);
		if (!result.parsed) return result;
		decoder.positionScaleX = positionScaleX;
		decoder.positionScaleY = positionScaleY;
		decoder.contactScaleX = contactScaleX;
		decoder.contactScaleY = contactScaleY;
		decoder.deviceType = deviceType;
		decoder.generation = 1;
		PrepareAreaTransforms(decoder);
		decoder.valid = true;
		result.decoded = DecodeSnapshot(decoder, static_cast<ULONG>(decodedPropertyCount),
			packetValues.data(), ContactPhase::Move, 1234, result.snapshot);
		return result;
	}

	size_t ComputeRtsActiveBindingCapacityForTesting(int maximumTouches) noexcept
	{
		return ComputeActiveBindingCapacity(maximumTouches);
	}

	bool RtsBindingBasicInvariantsForTesting() noexcept
	{
		RtsActiveBindingTable table(32);
		const RtsActiveContactBinding first = MakeTestingBinding(1, 11, 2, 7);
		const RtsActiveContactBinding second = MakeTestingBinding(
			2, 22, 3, 8, InputDeviceType::Touch);
		return table.Insert(first) == RtsBindingInsertResult::Inserted &&
			table.Insert(second) == RtsBindingInsertResult::Inserted &&
			table.ActiveBindingCount() == 2 && table.ActiveTouchBindingCount() == 1 &&
			table.Find(1, 11) && table.Find(2, 22) &&
			table.Insert(first) == RtsBindingInsertResult::Duplicate &&
			table.ActiveBindingCount() == 2 && table.ActiveTouchBindingCount() == 1 &&
			table.Erase(1, 11) && !table.Find(1, 11) && table.Find(2, 22) &&
			table.ActiveBindingCount() == 1 && table.ActiveTouchBindingCount() == 1 &&
			table.Erase(2, 22) && table.ActiveBindingCount() == 0 &&
			table.ActiveTouchBindingCount() == 0 && !table.Find(2, 22);
	}

	bool RtsBindingNonPowerOfTwoCapacityForTesting(size_t logicalCapacity) noexcept
	{
		RtsActiveBindingTable table(logicalCapacity);
		if (table.LogicalCapacity() != logicalCapacity) return false;
		const size_t insertedCount = logicalCapacity / 2u;
		for (size_t index = 0; index < insertedCount; ++index)
		{
			if (table.Insert(MakeTestingBinding(3u, static_cast<uint32_t>(index + 1u))) !=
				RtsBindingInsertResult::Inserted) return false;
		}
		for (size_t index = 0; index < insertedCount; ++index)
		{
			if (!table.Find(3u, static_cast<uint32_t>(index + 1u))) return false;
		}
		for (size_t index = 0; index < insertedCount; index += 2u)
		{
			if (!table.Erase(3u, static_cast<uint32_t>(index + 1u))) return false;
		}
		for (size_t index = 0; index < insertedCount; ++index)
		{
			const bool expected = (index % 2u) != 0;
			if ((table.Find(3u, static_cast<uint32_t>(index + 1u)) != nullptr) != expected)
				return false;
		}
		return table.ActiveBindingCount() == insertedCount / 2u;
	}

	bool RtsBindingRepeatedLifecycleForTesting() noexcept
	{
		RtsActiveBindingTable table(32);
		for (size_t iteration = 0; iteration < 10000; ++iteration)
		{
			const uint32_t contactId = static_cast<uint32_t>(iteration + 1u);
			if (table.Insert(MakeTestingBinding(4u, contactId)) !=
				RtsBindingInsertResult::Inserted || !table.Find(4u, contactId) ||
				!table.Erase(4u, contactId) || table.ActiveBindingCount() != 0 ||
				table.Find(4u, contactId)) return false;
		}
		return table.Insert(MakeTestingBinding(4u, 20001u)) ==
			RtsBindingInsertResult::Inserted && table.Find(4u, 20001u);
	}

	bool RtsBindingCollisionDeletionForTesting() noexcept
	{
		RtsActiveBindingTable table(32);
		std::array<uint32_t, 5> keys = {};
		if (!FindCollidingContactIds(32, 31, keys.data(), keys.size())) return false;
		for (size_t index = 0; index < 4; ++index)
		{
			if (table.Insert(MakeTestingBinding(17u, keys[index])) !=
				RtsBindingInsertResult::Inserted) return false;
		}
		if (!table.Erase(17u, keys[1]) || table.Find(17u, keys[1]) ||
			!table.Find(17u, keys[0]) || !table.Find(17u, keys[2]) ||
			!table.Find(17u, keys[3])) return false;
		return table.Insert(MakeTestingBinding(17u, keys[4])) ==
			RtsBindingInsertResult::Inserted && table.Find(17u, keys[4]) &&
			table.ActiveBindingCount() == 4;
	}

	bool RtsBindingCollisionChurnForTesting() noexcept
	{
		RtsActiveBindingTable table(96);
		std::array<uint32_t, 32> keys = {};
		if (!FindCollidingContactIds(96, 95, keys.data(), keys.size())) return false;
		for (size_t cycle = 0; cycle < 200; ++cycle)
		{
			for (uint32_t key : keys)
			{
				if (table.Insert(MakeTestingBinding(17u, key)) !=
					RtsBindingInsertResult::Inserted) return false;
			}
			for (size_t index = 0; index < keys.size(); index += 2u)
			{
				if (!table.Erase(17u, keys[index])) return false;
			}
			for (size_t index = 0; index < keys.size(); ++index)
			{
				const bool expected = (index % 2u) != 0;
				if ((table.Find(17u, keys[index]) != nullptr) != expected) return false;
			}
			for (size_t index = 0; index < keys.size(); index += 2u)
			{
				if (table.Insert(MakeTestingBinding(17u, keys[index], 0, cycle + 2u)) !=
					RtsBindingInsertResult::Inserted) return false;
			}
			for (uint32_t key : keys)
			{
				if (!table.Find(17u, key) || !table.Erase(17u, key)) return false;
			}
			if (table.ActiveBindingCount() != 0) return false;
		}
		return true;
	}

	bool RtsBindingCapacityExhaustionForTesting() noexcept
	{
		RtsActiveBindingTable table(32);
		std::array<uint32_t, 33> keys = {};
		if (!FindCollidingContactIds(32, 31, keys.data(), keys.size())) return false;
		for (size_t index = 0; index < table.LogicalCapacity(); ++index)
		{
			if (table.Insert(MakeTestingBinding(17u, keys[index])) !=
				RtsBindingInsertResult::Inserted) return false;
		}
		if (table.Insert(MakeTestingBinding(17u, keys.back())) != RtsBindingInsertResult::Full ||
			table.ActiveBindingCount() != table.LogicalCapacity()) return false;
		if (!table.Erase(17u, keys[0]) || table.ActiveBindingCount() != 31) return false;
		for (size_t index = 1; index < 32; ++index)
		{
			if (!table.Find(17u, keys[index])) return false;
		}
		return table.Insert(MakeTestingBinding(17u, keys.back())) ==
			RtsBindingInsertResult::Inserted && table.ActiveBindingCount() == 32 &&
			table.Find(17u, keys.back());
	}

	bool RtsBindingDuplicateRebindForTesting() noexcept
	{
		RtsActiveBindingTable table(32);
		const RtsActiveContactBinding oldBinding = MakeTestingBinding(8u, 9u, 1u, 10u);
		const RtsActiveContactBinding newBinding = MakeTestingBinding(8u, 9u, 2u, 11u);
		if (table.Insert(oldBinding) != RtsBindingInsertResult::Inserted ||
			table.Insert(newBinding) != RtsBindingInsertResult::Duplicate ||
			table.ActiveBindingCount() != 1 || !table.Erase(8u, 9u) ||
			table.Insert(newBinding) != RtsBindingInsertResult::Inserted) return false;
		const RtsActiveContactBinding* resolved = table.Find(8u, 9u);
		return resolved && resolved->decoderSlotIndex == 2u &&
			resolved->decoderGeneration == 11u && table.ActiveBindingCount() == 1;
	}

	bool RtsBindingGenerationMismatchForTesting() noexcept
	{
		RtsDecoderCache cache;
		cache.Reset();
		cache.BeginLifecycle();
		const TABLET_CONTEXT_ID contextId = 41;
		if (!PublishTestingDecoders(cache, &contextId, 1, 1.0f, 1.0f)) return false;
		const RtsContextDecoder* decoderA = cache.DecoderAt(0);
		if (!decoderA) return false;
		const RtsActiveContactBinding oldBinding = MakeTestingBinding(
			contextId, 5u, 0u, decoderA->generation);
		cache.Reset();
		cache.BeginLifecycle();
		if (!PublishTestingDecoders(cache, &contextId, 1, 2.0f, 2.0f)) return false;
		return cache.Resolve(oldBinding) == nullptr && cache.DecoderAt(0) &&
			cache.DecoderAt(0)->generation != oldBinding.decoderGeneration;
	}

	bool RtsLifecycleEnabledDisabledForTesting() noexcept
	{
		RtsDecoderCache cache;
		RtsActiveBindingTable bindings(32);
		cache.Reset();
		cache.BeginLifecycle();
		const TABLET_CONTEXT_ID contextId = 51;
		if (!PublishTestingDecoders(cache, &contextId, 1, 1.0f, 1.0f)) return false;
		const RtsContextDecoder* decoderA = cache.DecoderAt(0);
		if (!decoderA) return false;
		const RtsActiveContactBinding oldBinding = MakeTestingBinding(
			contextId, 6u, 0u, decoderA->generation);
		if (bindings.Insert(oldBinding) != RtsBindingInsertResult::Inserted) return false;
		bindings.Clear();
		cache.Reset();
		const bool disabled = !cache.LifecycleEnabled() && !cache.SharedPositionScaleValid() &&
			cache.DecoderAt(0) == nullptr && bindings.ActiveBindingCount() == 0;
		cache.BeginLifecycle();
		if (!PublishTestingDecoders(cache, &contextId, 1, 3.0f, 4.0f)) return false;
		return disabled && cache.Resolve(oldBinding) == nullptr &&
			bindings.Find(contextId, 6u) == nullptr;
	}

	bool RtsSourceRoutingForTesting() noexcept
	{
		using namespace SpeedEraser;
		RtsContextDecoder integrated,external;
		integrated.deviceType=external.deviceType=InputDeviceType::Pen;
		integrated.sourceDeviceKnown=external.sourceDeviceKnown=true;
		integrated.modernSourceApi=external.modernSourceApi=true;
		integrated.capabilitiesKnown=external.capabilitiesKnown=true;
		integrated.integrated=true;
		integrated.tabletContextId=11;external.tabletContextId=22;
		integrated.generation=5;external.generation=6;
		auto list=std::make_shared<PointerSourceList>();
		InputSource a;a.kind=SourceKind::IntegratedPen;a.cursorId=17;a.mappedMonitor=1;
		a.mappedWidth=1920;a.mappedHeight=1080;
		InputSource b=a;b.kind=SourceKind::ExternalPen;b.cursorId=18;b.mappedMonitor=2;
		list->push_back(a);list->push_back(b);
		integrated.pointerSources=external.pointerSources=list;
		const auto pen=SourceForCursor(integrated,17),tablet=SourceForCursor(external,18);
		if(pen.kind!=SourceKind::IntegratedPen || tablet.kind!=SourceKind::ExternalPen ||
			pen.contextId!=11 || tablet.contextId!=22 || pen.generation!=5)return false;
		if(SourceForCursor(integrated,18).kind!=SourceKind::Unknown)return false;
		{
			// 已映射到矩形但无显示器句柄的 Integrated 视为数位板；未映射矩形（读取失败）保持原判定。
			auto virtualList=std::make_shared<PointerSourceList>();
			InputSource v=a;v.cursorId=19;v.mappedMonitor=0;
			InputSource w=a;w.cursorId=20;w.mappedMonitor=0;w.mappedWidth=0;w.mappedHeight=0;
			virtualList->push_back(v);virtualList->push_back(w);
			auto virtualDecoder=integrated;virtualDecoder.pointerSources=virtualList;
			if(SourceForCursor(virtualDecoder,19).kind!=SourceKind::ExternalPen)return false;
			if(SourceForCursor(virtualDecoder,20).kind!=SourceKind::IntegratedPen)return false;
		}
		integrated.modernSourceApi=false;
		if(SourceForCursor(integrated,17).kind!=SourceKind::Unknown)return false;
		integrated.modernSourceApi=true;integrated.pointerSources.reset();
		const auto missing=SourceForCursor(integrated,17);
		if(missing.kind!=SourceKind::IntegratedPen || missing.mappedMonitor!=0)return false;
		list->insert(list->begin(),a);integrated.pointerSources=list;
		if(SourceForCursor(integrated,17).kind!=SourceKind::Unknown)return false;
		// 实际 contact mailbox 保留 Down 的元数据、倒转和压力；Move 不混入另一来源。
		ContactInputCoordinator coordinator;
		ContactSnapshot snapshot;snapshot.position={10,20};snapshot.qpc=100;
		snapshot.source=pen;snapshot.pressure=0.73f;snapshot.isInvertedCursor=true;
		if(!coordinator.PublishDown(11,17,InputDeviceType::Pen,snapshot))return false;
		ContactRecord* record=nullptr;
		if(!coordinator.TryDequeue(record) || !record)return false;
		const ContactHandle handle{record,record->Generation()};
		snapshot.position.x=12;snapshot.qpc=110;snapshot.source=tablet;
		if(!coordinator.PublishMove(11,17,snapshot))return false;
		ContactSnapshot actual;
		const bool passed=coordinator.TryReadSnapshot(handle,actual) && actual.source==pen &&
			actual.pressure==0.73f && actual.isInvertedCursor && record->DeviceType()==InputDeviceType::Pen;
		coordinator.PublishUp(11,17,snapshot);coordinator.Recycle(handle);
		return passed;
	}

	bool RtsLifecycleUpdateMappingForTesting() noexcept
	{
		RtsDecoderCache cache;
		RtsActiveBindingTable bindings(32);
		cache.Reset();
		cache.BeginLifecycle();
		const TABLET_CONTEXT_ID contextId = 61;
		if (!PublishTestingDecoders(cache, &contextId, 1, 0.5f, 0.5f)) return false;
		const RtsContextDecoder* decoderA = cache.DecoderAt(0);
		if (!decoderA) return false;
		const RtsActiveContactBinding oldBinding = MakeTestingBinding(
			contextId, 7u, 0u, decoderA->generation);
		bindings.Insert(oldBinding);
		bindings.Clear();
		cache.Reset();
		cache.BeginLifecycle();
		if (!PublishTestingDecoders(cache, &contextId, 1, 1.5f, 2.5f)) return false;
		return cache.Resolve(oldBinding) == nullptr && bindings.ActiveBindingCount() == 0 &&
			cache.SharedPositionScaleX() == 1.5f && cache.SharedPositionScaleY() == 2.5f;
	}

	bool RtsLifecycleTabletRemovedForTesting() noexcept
	{
		RtsDecoderCache cache;
		cache.Reset();
		cache.BeginLifecycle();
		const std::array<TABLET_CONTEXT_ID, 3> before = { 71, 72, 73 };
		if (!PublishTestingDecoders(cache, before.data(), before.size(), 1.0f, 1.0f)) return false;
		cache.Reset();
		cache.BeginLifecycle();
		const std::array<TABLET_CONTEXT_ID, 2> after = { 71, 73 };
		if (!PublishTestingDecoders(cache, after.data(), after.size(), 2.0f, 2.0f)) return false;
		return cache.FindSlot(71) != kContextDecoderCapacity &&
			cache.FindSlot(72) == kContextDecoderCapacity &&
			cache.FindSlot(73) != kContextDecoderCapacity;
	}

	bool RtsLifecycleTabletAddedForTesting() noexcept
	{
		RtsDecoderCache cache;
		cache.Reset();
		cache.BeginLifecycle();
		const std::array<TABLET_CONTEXT_ID, 2> before = { 81, 83 };
		if (!PublishTestingDecoders(cache, before.data(), before.size(), 1.0f, 1.0f)) return false;
		const size_t slotA = cache.FindSlot(81);
		const size_t slotC = cache.FindSlot(83);
		const uint64_t generationA = cache.DecoderAt(slotA)->generation;
		const uint64_t generationC = cache.DecoderAt(slotC)->generation;
		if (!cache.PublishIncremental(MakeTestingDecoder(82))) return false;
		return cache.FindSlot(81) == slotA && cache.FindSlot(83) == slotC &&
			cache.FindSlot(82) != kContextDecoderCapacity &&
			cache.DecoderAt(slotA)->generation == generationA &&
			cache.DecoderAt(slotC)->generation == generationC;
	}

	bool RtsLifecycleTabletAddedFallbackForTesting() noexcept
	{
		RtsDecoderCache cache;
		cache.Reset();
		cache.BeginLifecycle();
		const std::array<TABLET_CONTEXT_ID, 2> before = { 91, 93 };
		if (!PublishTestingDecoders(cache, before.data(), before.size(), 1.0f, 1.0f)) return false;
		const RtsActiveContactBinding oldBinding = MakeTestingBinding(
			91u, 8u, cache.FindSlot(91), cache.DecoderAt(cache.FindSlot(91))->generation);
		cache.Reset();
		cache.BeginLifecycle();
		const std::array<TABLET_CONTEXT_ID, 3> rebuilt = { 91, 92, 93 };
		if (!PublishTestingDecoders(cache, rebuilt.data(), rebuilt.size(), 2.0f, 2.0f)) return false;
		const RtsContextDecoder* decoderA = cache.DecoderAt(cache.FindSlot(91));
		const RtsContextDecoder* decoderB = cache.DecoderAt(cache.FindSlot(92));
		const RtsContextDecoder* decoderC = cache.DecoderAt(cache.FindSlot(93));
		return cache.Resolve(oldBinding) == nullptr && decoderA && decoderB && decoderC &&
			decoderA->generation == decoderB->generation &&
			decoderB->generation == decoderC->generation;
	}

	bool RtsSharedScaleCompatibilityForTesting() noexcept
	{
		RtsDecoderCache cache;
		cache.Reset();
		cache.BeginLifecycle();
		std::array<RtsContextDecoder, kContextDecoderCapacity> staged = {};
		staged[0] = MakeTestingDecoder(102, InputDeviceType::Touch);
		staged[0].propertyCount = 4;
		staged[0].width = { {}, 2, true };
		staged[0].height = { {}, 3, true };
		const PROPERTY_METRICS axis={0,10000,PROPERTY_UNITS_CENTIMETERS,1000.0f};
		staged[0].xAxis={axis,0,true};staged[0].yAxis={axis,1,true};
		staged[0].width.metrics=axis;staged[0].height.metrics=axis;
		staged[0].contactScaleX = 2.0f;
		staged[0].contactScaleY = 3.0f;
		staged[1] = MakeTestingDecoder(101);
		if (!cache.PublishStaged(staged, 2, 0.25f, 0.5f)) return false;
		const RtsContextDecoder* decoder = cache.DecoderAt(cache.FindSlot(102));
		const std::array<LONG, 4> packet = { 40, 20, 5, 4 };
		ContactSnapshot snapshot;
		return decoder && DecodeSnapshot(*decoder, 4, packet.data(), ContactPhase::Move, 1, snapshot) &&
			snapshot.position.x == 10.0f && snapshot.position.y == 10.0f &&
			snapshot.contactAreaUnits == SpeedEraser::ContactAreaUnits::CanvasPixels &&
			snapshot.contactSize.width == 1.25f && std::abs(snapshot.contactSize.height - 4.0f / 3.0f) < 0.00001f; // 公式 E：宽 5×|0.25|，高 4×|0.5×2/3|
	}

	bool RtsErrorPreservesDecoderLifecycleForTesting() noexcept
	{
		RtsDecoderCache cache;
		RtsActiveBindingTable bindings(32);
		ContactInputCoordinator coordinator(32);
		cache.Reset();
		cache.BeginLifecycle();
		constexpr TABLET_CONTEXT_ID contextId = 111;
		constexpr uint32_t contactId = 9;
		if (!PublishTestingDecoders(cache, &contextId, 1, 0.25f, 0.5f)) return false;
		const size_t decoderSlot = cache.FindSlot(contextId);
		const RtsContextDecoder* decoder = cache.DecoderAt(decoderSlot);
		if (!decoder) return false;
		const uint64_t generation = cache.Generation();
		if (bindings.Insert(MakeTestingBinding(
			contextId, contactId, decoderSlot, decoder->generation)) !=
			RtsBindingInsertResult::Inserted) return false;

		ContactSnapshot down;
		down.position = { 10.0f, 20.0f };
		down.qpc = 100;
		down.phase = ContactPhase::Down;
		if (!coordinator.PublishDown(
			contextId, contactId, InputDeviceType::Pen, down)) return false;
		ContactRecord* record = nullptr;
		if (!coordinator.TryDequeue(record) || !record)
		{
			coordinator.CloseAllProducerContacts(101);
			return false;
		}
		const ContactHandle handle{ record, record->Generation() };

		// Error 的共享 helper 只关闭 active contact，不重置 decoder lifecycle。
		ClearActiveBindingsAndCloseContacts(bindings, coordinator, 102);
		ContactSnapshot cancelled;
		const bool contactCancelled = coordinator.TryReadSnapshot(handle, cancelled) &&
			cancelled.phase == ContactPhase::Cancelled;
		const RtsContextDecoder* preservedDecoder = cache.DecoderAt(decoderSlot);
		const bool lifecyclePreserved = bindings.ActiveBindingCount() == 0 &&
			preservedDecoder && cache.Generation() == generation && cache.LifecycleEnabled() &&
			cache.SharedPositionScaleValid() && cache.SharedPositionScaleX() == 0.25f &&
			cache.SharedPositionScaleY() == 0.5f &&
			preservedDecoder->generation == generation;

		const RtsActiveContactBinding nextBinding = MakeTestingBinding(
			contextId, contactId, decoderSlot, generation);
		const bool rebound = bindings.Insert(nextBinding) == RtsBindingInsertResult::Inserted;
		const RtsActiveContactBinding* resolvedBinding = bindings.Find(contextId, contactId);
		const RtsContextDecoder* resolvedDecoder = resolvedBinding
			? cache.Resolve(*resolvedBinding) : nullptr;
		const std::array<LONG, 2> packet = { 40, 20 };
		ContactSnapshot decodedSnapshot;
		const bool decoded = resolvedDecoder && DecodeSnapshot(*resolvedDecoder,
			static_cast<ULONG>(packet.size()), packet.data(), ContactPhase::Down,
			103, decodedSnapshot) && decodedSnapshot.position.x == 10.0f &&
			decodedSnapshot.position.y == 10.0f;

		bindings.Clear();
		coordinator.Recycle(handle);
		return contactCancelled && lifecyclePreserved && rebound && decoded;
	}

	bool RtsInAirCacheHitMissForTesting() noexcept
	{
		RtsDecoderCache cache;
		cache.Reset();
		cache.BeginLifecycle();
		constexpr TABLET_CONTEXT_ID contextId = 121;
		if (!PublishTestingDecoders(cache, &contextId, 1, 0.5f, 0.25f)) return false;
		const uint64_t generation = cache.Generation();
		const RtsContextDecoder* hit = FindCachedContextDecoder(cache, contextId);
		const RtsContextDecoder* miss = FindCachedContextDecoder(cache, contextId + 1u);
		const std::array<LONG, 2> packet = { 20, 40 };
		ContactSnapshot snapshot;
		return hit && !miss && DecodeSnapshot(*hit, static_cast<ULONG>(packet.size()),
			packet.data(), ContactPhase::Move, 200, snapshot) &&
			snapshot.position.x == 10.0f && snapshot.position.y == 10.0f &&
			cache.Generation() == generation;
	}

	bool RtsStateGateForTesting() noexcept
	{
		std::mutex writerMutex;
		std::atomic<uint32_t> state = 0;
		std::atomic<bool> writerEntered = false;
		std::thread writer;
		bool writerBitPublished = false;
		bool secondPacketRejected = false;
		bool writerWaitedForReader = false;
		{
			RtsPacketStateGuard firstPacket(state);
			if (!firstPacket) return false;
			writer = std::thread([&]
				{
					RtsStateWriterGuard stateWriter(writerMutex, state);
					writerEntered.store(true, std::memory_order_release);
				});
			const ULONGLONG deadline = GetTickCount64() + 2000u;
			while ((state.load(std::memory_order_acquire) & kRtsStateWriterBit) == 0 &&
				GetTickCount64() < deadline)
				std::this_thread::yield();
			writerBitPublished =
				(state.load(std::memory_order_acquire) & kRtsStateWriterBit) != 0;
			RtsPacketStateGuard secondPacket(state);
			secondPacketRejected = !secondPacket;
			writerWaitedForReader = !writerEntered.load(std::memory_order_acquire);
		}
		writer.join();
		RtsPacketStateGuard packetAfterWriter(state);
		return writerBitPublished && secondPacketRejected && writerWaitedForReader &&
			writerEntered.load(std::memory_order_acquire) && state.load(std::memory_order_acquire) == 1u &&
			packetAfterWriter;
	}

#endif

	struct RealTimeStylusInputImpl
	{
		Microsoft::WRL::ComPtr<IRealTimeStylus> stylus;
		Microsoft::WRL::ComPtr<IRealTimeStylus3> stylus3;
		Microsoft::WRL::ComPtr<IStylusSyncPlugin> plugin;
		ContactInputCoordinator* coordinator = nullptr;
		DrawingCursorEventSink* drawingCursorSink = nullptr;
		// 尝试期使用独立监督，成功后恢复 Host 的有效 lifetime signal。
		Shutdown::FailedCleanupSignal failedCleanup;
		bool comInitialized = false;
		bool pluginAdded = false;
		bool initialized = false;
		bool basicPacketDescription = false;
		RtsStartup::AttemptResult startupResult;
		std::string startupInformation;
		// 只保护诊断借用与插件释放；不把诊断锁带入 RTS callback 或 COM 调用。
		mutable std::mutex diagnosticsMutex;
		StylusSyncPlugin* diagnosticsPlugin = nullptr;
	};

	RealTimeStylusInput::RealTimeStylusInput()
		: impl_(std::make_unique<RealTimeStylusInputImpl>())
	{
	}

	RealTimeStylusInput::~RealTimeStylusInput()
	{
		Shutdown();
	}

#if defined(DRAW3_RTS_DIAGNOSTICS)
	void RealTimeStylusInput::SetRtsTraceEnabled(bool enabled) noexcept
	{
		ConfigureRtsTrace(enabled);
	}
#endif

	bool RealTimeStylusInput::Initialize(HWND window, ContactInputCoordinator& coordinator,
		DrawingCursorEventSink* drawingCursorSink, Shutdown::FailedCleanupSignal failedCleanup)
	{
		if (!window || impl_->initialized)
		{
			failedCleanup.BeginKnownFailure();
			return false;
		}
		impl_->startupInformation.clear();
		const bool initialized = RtsStartup::InitializeWithFallback(failedCleanup,
			[&](RtsStartup::PacketProfile profile, Shutdown::FailedCleanupSignal signal)
			{
				const bool ready = InitializeAttempt(window, coordinator, drawingCursorSink, signal,
					profile == RtsStartup::PacketProfile::BasicXY);
				return ready ? RtsStartup::AttemptResult{} : impl_->startupResult;
			},
			[&]() noexcept { Shutdown(); },
			[&](RtsStartup::PacketProfile profile, const RtsStartup::AttemptResult& outcome)
			{
				const bool basic = profile == RtsStartup::PacketProfile::BasicXY;
				// 最多两次初始化尝试；记录失败阶段，不依赖控制台开关。
				try
				{
					impl_->startupInformation += FormatDiagnosticRtsAttempt(RtsStartup::ProfileName(profile),
						RtsStartup::StageName(outcome.stage), outcome.result);
				}
				catch (...) {} // 诊断分配失败不改变输入后端选择。
				// 成功尝试为 Info，失败尝试按原 stderr 语义记 Warn。
				DiagnosticOutput::Printf(outcome.Ready() ? DiagnosticOutput::ErrInfo
					: DiagnosticOutput::Target{ DiagnosticOutput::Stream::Error },
					"[RTS] attempt=%u profile=%s stage=%s hr=0x%08lx initialized=%d cleanup=%s\n",
					basic ? 2u : 1u, RtsStartup::ProfileName(profile), RtsStartup::StageName(outcome.stage),
					static_cast<unsigned long>(outcome.result), outcome.Ready(), outcome.Ready() ? "not-needed" : "complete");
			});
		// 成功实例不能继续借用已取消的 attempt signal。
		if (initialized) impl_->failedCleanup = failedCleanup;
		return initialized;
	}

	std::string RealTimeStylusInput::StartupInformation() const
	{
		return impl_->startupInformation;
	}

	bool RealTimeStylusInput::InitializeAttempt(HWND window, ContactInputCoordinator& coordinator,
		DrawingCursorEventSink* drawingCursorSink, Shutdown::FailedCleanupSignal failedCleanup,
		bool basicPacketDescription)
	{
		impl_->failedCleanup = failedCleanup;
		impl_->startupResult = {};
		impl_->basicPacketDescription = basicPacketDescription;
		const auto observe = [&](RtsStartup::FailureStage stage, HRESULT result) noexcept
		{
			if (FAILED(result))
			{
				impl_->startupResult = { stage, result };
				impl_->failedCleanup.BeginKnownFailure();
			}
		};
		impl_->coordinator = &coordinator;
		impl_->drawingCursorSink = drawingCursorSink;
		DWORD windowProcessId = 0;
		const DWORD windowThreadId = GetWindowThreadProcessId(window, &windowProcessId);
#if defined(DRAW3_RTS_DIAGNOSTICS)
		RtsInitializationTrace traceState;
		traceState.currentThreadId = GetCurrentThreadId();
		traceState.windowThreadId = windowThreadId;
		traceState.windowHandle = reinterpret_cast<UINT_PTR>(window);
		traceState.windowStyle = GetWindowLongPtrW(window, GWL_STYLE);
		traceState.windowExtendedStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
		traceState.tabletServiceFlags = reinterpret_cast<ULONG_PTR>(
			GetProp(window, MICROSOFT_TABLETPENSERVICE_PROPERTY));
		traceState.digitizer = GetSystemMetrics(SM_DIGITIZER);
		traceState.maximumTouches = GetSystemMetrics(SM_MAXIMUMTOUCHES);
		traceState.dataInterest = static_cast<uint32_t>(kProductionRtsDataInterest);
		auto logTrace = [&]() noexcept { LogRtsInitializationState(traceState); };
#endif
		DiagnosticOutput::Line() << "[RTS] initialize currentThread=" << GetCurrentThreadId()
			<< " windowThread=" << windowThreadId
			<< " digitizer=0x" << std::hex << GetSystemMetrics(SM_DIGITIZER) << std::dec
			<< " maxTouches=" << GetSystemMetrics(SM_MAXIMUMTOUCHES)
			<< " tabletWindowFlags=0x" << std::hex
			<< reinterpret_cast<ULONG_PTR>(GetProp(window, MICROSOFT_TABLETPENSERVICE_PROPERTY))
			<< std::dec << std::endl;

		HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		observe(RtsStartup::FailureStage::Com, result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
		traceState.coInitializeResult = result;
#endif
		if (FAILED(result))
		{
			impl_->failedCleanup.BeginKnownFailure();
			LogHResult("CoInitializeEx(COINIT_MULTITHREADED)", result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
			logTrace();
#endif
			impl_->coordinator = nullptr;
			impl_->drawingCursorSink = nullptr;
			return false;
		}
		impl_->comInitialized = true;

		result = CoCreateInstance(__uuidof(RealTimeStylus), nullptr, CLSCTX_INPROC_SERVER,
			IID_PPV_ARGS(impl_->stylus.ReleaseAndGetAddressOf()));
		observe(RtsStartup::FailureStage::Create, result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
		traceState.createStylusResult = result;
#endif
		if (FAILED(result))
		{
			impl_->failedCleanup.BeginKnownFailure();
			LogHResult("CoCreateInstance(RealTimeStylus)", result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
			logTrace();
#endif
			return false;
		}

		result = impl_->stylus->put_HWND(reinterpret_cast<HANDLE_PTR>(window));
		observe(RtsStartup::FailureStage::Hwnd, result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
		traceState.putHwndResult = result;
#endif
		if (FAILED(result))
		{
			impl_->failedCleanup.BeginKnownFailure();
			LogHResult("Bind RealTimeStylus HWND", result);
		}
		if (SUCCEEDED(result))
		{
			result = impl_->stylus->SetAllTabletsMode(TRUE); // 同时接收鼠标、笔和触摸。
			observe(RtsStartup::FailureStage::AllTablets, result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
			traceState.setAllTabletsModeResult = result;
#endif
		}
		if (FAILED(result))
		{
			impl_->failedCleanup.BeginKnownFailure();
			LogHResult("Set RealTimeStylus all-tablets mode", result);
		}
		if (SUCCEEDED(result))
		{
			const GUID* desiredPacketProperties = basicPacketDescription
				? kRequiredPacketProperties.data() : kExtendedPacketProperties.data();
			const ULONG desiredPacketPropertyCount = static_cast<ULONG>(basicPacketDescription
				? kRequiredPacketProperties.size() : kExtendedPacketProperties.size());
			result = impl_->stylus->SetDesiredPacketDescription(
				desiredPacketPropertyCount, desiredPacketProperties);
			observe(RtsStartup::FailureStage::PacketDescription, result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
			if (basicPacketDescription) traceState.fallbackPacketDescriptionResult = result;
			else traceState.desiredPacketDescriptionResult = result;
			if (SUCCEEDED(result))
			{
				traceState.selectedPacketPropertyCount = desiredPacketPropertyCount;
				traceState.selectedPacketDescription = basicPacketDescription
					? "X,Y" : "X,Y,Pressure,XTilt,YTilt,Azimuth,Altitude,Width,Height";
			}
#endif
		}
		if (FAILED(result))
		{
			impl_->failedCleanup.BeginKnownFailure();
			LogHResult("Set RealTimeStylus packet description", result);
		}
		if (SUCCEEDED(result))
		{
			Microsoft::WRL::ComPtr<IRealTimeStylus2> stylus2;
			const HRESULT stylus2Result = impl_->stylus.As(&stylus2);
#if defined(DRAW3_RTS_DIAGNOSTICS)
			traceState.queryStylus2Result = stylus2Result;
#endif
			if (SUCCEEDED(stylus2Result))
			{
				// 窗口标志负责多点 opt-in；这里关闭轻拂，避免笔输入被系统手势延迟或接管。
				const HRESULT flicksResult = stylus2->put_FlicksEnabled(FALSE);
#if defined(DRAW3_RTS_DIAGNOSTICS)
				traceState.disableFlicksResult = flicksResult;
#endif
				if (FAILED(flicksResult)) LogHResult("Disable RealTimeStylus flicks", flicksResult);
			}
		}
		if (SUCCEEDED(result))
		{
			result = impl_->stylus.As(&impl_->stylus3);
			observe(RtsStartup::FailureStage::InputConfiguration, result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
			traceState.queryStylus3Result = result;
#endif
		}
		if (SUCCEEDED(result))
		{
			result = impl_->stylus3->put_MultiTouchEnabled(TRUE);
			observe(RtsStartup::FailureStage::InputConfiguration, result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
			traceState.enableMultiTouchResult = result;
#endif
		}
		if (SUCCEEDED(result))
		{
			BOOL multiTouchEnabled = FALSE;
			const HRESULT verifyResult = impl_->stylus3->get_MultiTouchEnabled(&multiTouchEnabled);
#if defined(DRAW3_RTS_DIAGNOSTICS)
			traceState.readMultiTouchResult = verifyResult;
			traceState.multiTouchEnabled = multiTouchEnabled;
#endif
			if (SUCCEEDED(verifyResult))
				DiagnosticOutput::Line(DiagnosticOutput::OutInfo) << "[RTS] MultiTouchEnabled=" << (multiTouchEnabled ? "true" : "false") << std::endl;
			else
				LogHResult("Read RealTimeStylus multi-touch state", verifyResult);
		}
		if (FAILED(result))
		{
			impl_->failedCleanup.BeginKnownFailure();
			LogHResult("Configure RealTimeStylus multi-contact input", result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
			logTrace();
#endif
			return false;
		}

		auto* plugin = new (std::nothrow) StylusSyncPlugin(coordinator, drawingCursorSink, window);
		if (!plugin)
		{
			observe(RtsStartup::FailureStage::PluginAllocation, E_OUTOFMEMORY);
			impl_->failedCleanup.BeginKnownFailure();
#if defined(DRAW3_RTS_DIAGNOSTICS)
			logTrace();
#endif
			return false;
		}
		if (FAILED(plugin->MarshalerResult()))
		{
			observe(RtsStartup::FailureStage::Marshaler, plugin->MarshalerResult());
			impl_->failedCleanup.BeginKnownFailure();
			LogHResult("CoCreateFreeThreadedMarshaler", plugin->MarshalerResult());
#if defined(DRAW3_RTS_DIAGNOSTICS)
			traceState.marshalerResult = plugin->MarshalerResult();
			logTrace();
#endif
			plugin->Release();
			return false;
		}
		if (FAILED(plugin->CallbackGateResult()))
		{
			observe(RtsStartup::FailureStage::PluginGate, plugin->CallbackGateResult());
			LogHResult("Create RTS callback drain event", plugin->CallbackGateResult());
			plugin->Release();
			return false;
		}
		impl_->plugin.Attach(plugin);
		{
			std::scoped_lock lock(impl_->diagnosticsMutex);
			impl_->diagnosticsPlugin=plugin;
		}
		result = impl_->stylus->AddStylusSyncPlugin(0, impl_->plugin.Get());
		observe(RtsStartup::FailureStage::AddPlugin, result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
		traceState.marshalerResult = plugin->MarshalerResult();
		traceState.addPluginResult = result;
#endif
		if (FAILED(result))
		{
			impl_->failedCleanup.BeginKnownFailure();
			LogHResult("AddStylusSyncPlugin", result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
			logTrace();
#endif
			return false;
		}
		impl_->pluginAdded = true;

		result = impl_->stylus->put_Enabled(TRUE);
		observe(RtsStartup::FailureStage::Enable, result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
		traceState.enableStylusResult = result;
#endif
		if (FAILED(result))
		{
			impl_->failedCleanup.BeginKnownFailure();
			LogHResult("Enable RealTimeStylus", result);
#if defined(DRAW3_RTS_DIAGNOSTICS)
			logTrace();
#endif
			return false;
		}
		impl_->initialized = true;
#if defined(DRAW3_RTS_DIAGNOSTICS)
		logTrace();
#endif
		return true;
	}

	void RealTimeStylusInput::Shutdown(Shutdown::FailedCleanupSignal failedCleanup) noexcept
	{
		// 换窗发生在启动监督结束之后，清理沿用本次操作的失败截止。
		if (impl_) impl_->failedCleanup = failedCleanup;
		Shutdown();
	}

	void RealTimeStylusInput::Shutdown() noexcept
	{
		if (!impl_) return;
		auto* plugin = static_cast<StylusSyncPlugin*>(impl_->plugin.Get());
		// 先单调关业务准入；禁止持 state/diagnostics 锁调用可能同步回调的 COM。
		if (plugin) plugin->CloseCallbacks();
		{
			std::scoped_lock lock(impl_->diagnosticsMutex);
			impl_->diagnosticsPlugin = nullptr;
		}
		Microsoft::WRL::ComPtr<IStylusSyncPlugin> removedPlugin;
		if (impl_->stylus)
		{
			const HRESULT disableResult = impl_->stylus->put_Enabled(FALSE);
			// 状态核实仍属于本次已知失败清理，不能给它重置或延长截止。
			if (FAILED(disableResult)) impl_->failedCleanup.BeginKnownFailure();
			const auto disabled = RtsStartup::VerifyDisabled(disableResult, [&](BOOL* enabled) noexcept
				{ return impl_->stylus->get_Enabled(enabled); });
			if (!disabled.StopProven() && impl_->pluginAdded)
				impl_->failedCleanup.FailUnprovenProducerStop();
			if (FAILED(disableResult))
			{
				LogHResult("Disable RealTimeStylus", disableResult);
				LogHResult("Verify RealTimeStylus enabled state after disable failure", disabled.enabledResult);
			}
			if (impl_->pluginAdded)
			{
				const HRESULT removeResult = impl_->stylus->RemoveStylusSyncPlugin(
					0, removedPlugin.ReleaseAndGetAddressOf());
				// 两个强引用都保留到 COM 释放之后；失败不得先撤借用对象再继续降级。
				if (FAILED(removeResult)) impl_->failedCleanup.FailUnprovenProducerStop();
				impl_->pluginAdded = false;
			}
		}
		if (plugin && !plugin->DrainCallbacks()) impl_->failedCleanup.FailUnprovenProducerStop();
		if (plugin) plugin->ClosePenFeedbackContacts();
		if (impl_->coordinator) impl_->coordinator->CloseAllProducerContacts(QueryQpc());
		if (impl_->drawingCursorSink) impl_->drawingCursorSink->ClearPenCursorSampleForContact(0);
		impl_->stylus3.Reset();
		impl_->stylus.Reset();
		removedPlugin.Reset();
		impl_->plugin.Reset();
#if defined(DRAW3_RTS_DIAGNOSTICS)
		FlushRtsCallbackTrace();
#endif
		impl_->coordinator = nullptr;
		impl_->drawingCursorSink = nullptr;
		impl_->initialized = false;
		if (impl_->comInitialized)
		{
			CoUninitialize();
			impl_->comInitialized = false;
		}
	}

	bool RealTimeStylusInput::UsesBasicPacketDescription() const noexcept
	{
		return impl_ && impl_->initialized && impl_->basicPacketDescription;
	}

	void RealTimeStylusInput::EnableContactPublication() noexcept
	{
		if (impl_ && impl_->initialized && impl_->plugin)
			static_cast<StylusSyncPlugin*>(impl_->plugin.Get())->EnableContactPublication();
	}

	bool RealTimeStylusInput::TraceTouchAreaDiagnostics(const SpeedEraser::InputSource& requested) const noexcept
	{
		// 仅在 TouchArea 调试开关门内调用：写入日志 TouchArea 通道，标准流模式仍写 stderr。
		constexpr DiagnosticOutput::Target touchAreaTarget{ DiagnosticOutput::Stream::Error,
			Inkeys::Log::Channel::TouchArea, Inkeys::Log::Module::Input };
		std::array<RtsContextDecoder,kContextDecoderCapacity> contexts;
		size_t count=0;bool copied=false;
		{
			std::scoped_lock lock(impl_->diagnosticsMutex);
			if(impl_->diagnosticsPlugin)
				copied=impl_->diagnosticsPlugin->CopyTouchAreaContexts(requested,contexts,count);
		}
		// 释放生命周期/缓存锁之后才格式化和输出；不依赖 DRAW3_RTS_DIAGNOSTICS。
		if(!copied || count==0)
		{
			DiagnosticOutput::Printf(touchAreaTarget,"[TouchAreaDevice] cache=%s requestedTcid=%u requestedGen=%llu touchContexts=%zu (no substitute Mouse/Pen metadata)\n",
				copied?"no-matching-touch":"not-ready-or-busy",requested.contextId,
				static_cast<unsigned long long>(requested.generation),count);
			return false;
		}
		for(size_t i=0;i<count;++i)
		{
			const auto& d=contexts[i];
			const auto source=SourceForCursor(d,requested.contextId?requested.cursorId:0);
			DiagnosticOutput::Printf(touchAreaTarget,
				"[TouchAreaDevice] cache=snapshot tcid=%u gen=%llu cid=%u inputType=Touch source=%s recognition=%u kindKnown=%d capsKnown=%d integrated=%d modernAPI=%d mappedMonitor=%p mappedRect=(%d,%d,%d,%d) mapping=%s\n",
				static_cast<unsigned>(d.tabletContextId),static_cast<unsigned long long>(d.generation),source.cursorId,
				SpeedEraser::SourceKindName(source.kind),static_cast<unsigned>(source.recognition),d.sourceDeviceKnown,d.capabilitiesKnown,
				d.integrated,d.modernSourceApi,reinterpret_cast<void*>(source.mappedMonitor),
				source.mappedLeft,source.mappedTop,source.mappedWidth,source.mappedHeight,
				requested.contextId?"same-cursor-source":"awaiting-touch-cursor");
			DiagnosticOutput::Printf(touchAreaTarget,
				"[TouchAreaDevice] tcid=%u gen=%llu contextScale=%.9gx%.9g contextMeaning=ink-to-digitizer positionScale=%.9gx%.9g positionMeaning=canvasPx=packetXY*sharedPositionScale lengthMeaning=E:raw*Cx(native)->size-span=axis-span->position-linear-part translationApplied=0\n",
				static_cast<unsigned>(d.tabletContextId),static_cast<unsigned long long>(d.generation),
				d.contactScaleX,d.contactScaleY,d.positionScaleX,d.positionScaleY);
			const std::array<const PacketPropertyMetadata*,4> properties={&d.xAxis,&d.yAxis,&d.width,&d.height};
			constexpr const char* labels[]={"X","Y","WIDTH","HEIGHT"};
			for(size_t j=0;j<properties.size();++j)
			{
				const auto& p=*properties[j];const auto& g=p.guid;
				char guid[40]{};
				std::snprintf(guid,sizeof(guid),"{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
					static_cast<unsigned long>(g.Data1),static_cast<unsigned>(g.Data2),static_cast<unsigned>(g.Data3),
					static_cast<unsigned>(g.Data4[0]),static_cast<unsigned>(g.Data4[1]),
					static_cast<unsigned>(g.Data4[2]),static_cast<unsigned>(g.Data4[3]),
					static_cast<unsigned>(g.Data4[4]),static_cast<unsigned>(g.Data4[5]),
					static_cast<unsigned>(g.Data4[6]),static_cast<unsigned>(g.Data4[7]));
				DiagnosticOutput::Printf(touchAreaTarget,"[TouchAreaDevice] tcid=%u gen=%llu %s present=%d guid=%s index=%ld Units=%u(%s) fResolution=%.9g nLogicalMin=%ld nLogicalMax=%ld\n",
					static_cast<unsigned>(d.tabletContextId),static_cast<unsigned long long>(d.generation),labels[j],p.present,guid,
					p.present?static_cast<long>(p.index):-1L,static_cast<unsigned>(p.metrics.Units),
					SpeedEraser::ContactPropertyUnitName(p.metrics.Units),p.metrics.fResolution,p.metrics.nLogicalMin,p.metrics.nLogicalMax);
			}
			for(size_t j=0;j<2;++j)
			{
				const auto& transform=j==0?d.widthTransform:d.heightTransform;
				DiagnosticOutput::Printf(touchAreaTarget,"[TouchAreaDevice] tcid=%u gen=%llu %s status=%s formula=E portrait=%d axisSpanPerSizeSpan=%.12g spanToCanvasPx=%.12g\n",
					static_cast<unsigned>(d.tabletContextId),static_cast<unsigned long long>(d.generation),j==0?"WIDTH":"HEIGHT",
					SpeedEraser::ContactAreaUnitsName(transform.status),d.portrait?1:0,
					transform.spanToAxis,transform.spanToCanvas);
			}
		}
		DiagnosticOutput::Wake();
		return true;
	}

	void NotifyRtsDisplayChanged() noexcept
	{
		rtsDisplayRevision.fetch_add(1, std::memory_order_acq_rel);
	}

	bool RealTimeStylusInput::IsInitialized() const noexcept
	{
		return impl_ && impl_->initialized;
	}
}
