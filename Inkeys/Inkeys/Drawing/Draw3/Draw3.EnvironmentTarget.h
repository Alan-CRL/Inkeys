#pragma once

#include "Draw3.Bridge.h"
#include "Draw3.EnvironmentTransaction.h"
#include <array>
#include <charconv>
#include <cstdio>
#include <windows.h>
#include <d3d11.h>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <system_error>
#include <utility>

namespace Inkeys::Drawing::Draw3
{
	// 只计算 Draw3 使用的非压缩格式的像素载荷，不计驱动分配的对齐与开销。
	inline std::uint64_t TexturePayloadBytes(const D3D11_TEXTURE2D_DESC& desc) noexcept
	{
		unsigned bytesPerPixel;
		switch (desc.Format)
		{
		case DXGI_FORMAT_B8G8R8A8_UNORM:
		case DXGI_FORMAT_R8G8B8A8_UNORM: bytesPerPixel = 4; break;
		case DXGI_FORMAT_R16_FLOAT: bytesPerPixel = 2; break;
		default: return 0;
		}
		std::uint64_t pixels = 0;
		UINT width = desc.Width, height = desc.Height;
		for (UINT mip = 0; mip < desc.MipLevels; ++mip)
		{
			pixels += std::uint64_t(width) * height;
			if (width > 1) width /= 2;
			if (height > 1) height /= 2;
		}
		return pixels * bytesPerPixel * desc.ArraySize * desc.SampleDesc.Count;
	}

	inline std::uint64_t TexturePayloadBytes(ID3D11Texture2D* texture) noexcept
	{
		if (!texture) return 0;
		D3D11_TEXTURE2D_DESC desc{};
		texture->GetDesc(&desc);
		return TexturePayloadBytes(desc);
	}

	struct GpuPoolWatermark
	{
		std::uint64_t bytes = 0;
		std::size_t pages = 0;
	};

	// 物理页随纹理一起移动。重排失败销毁候选，清空或回收时退还相同载荷。
	class GpuPoolPageAllocation
	{
	public:
		GpuPoolPageAllocation() = default;
		~GpuPoolPageAllocation() { Release(); }
		GpuPoolPageAllocation(const GpuPoolPageAllocation&) = delete;
		GpuPoolPageAllocation& operator=(const GpuPoolPageAllocation&) = delete;
		GpuPoolPageAllocation(GpuPoolPageAllocation&& other) noexcept { *this = std::move(other); }
		GpuPoolPageAllocation& operator=(GpuPoolPageAllocation&& other) noexcept
		{
			if (this != &other)
			{
				Release();
				watermark_ = std::exchange(other.watermark_, nullptr);
				bytes_ = other.bytes_;
			}
			return *this;
		}

		void Record(GpuPoolWatermark& watermark, std::uint64_t bytes) noexcept
		{
			Release();
			watermark_ = &watermark;
			bytes_ = bytes;
			watermark_->bytes += bytes_;
			++watermark_->pages;
		}

	private:
		void Release() noexcept
		{
			if (!watermark_) return;
			watermark_->bytes -= bytes_;
			--watermark_->pages;
		}
		GpuPoolWatermark* watermark_ = nullptr;
		std::uint64_t bytes_ = 0;
	};

	inline std::optional<double> VideoMemoryUsageMiB(std::optional<std::uint64_t> local,
		std::optional<std::uint64_t> nonLocal) noexcept
	{
		if (!local && !nonLocal) return std::nullopt;
		return (double(local.value_or(0)) + double(nonLocal.value_or(0))) / (1024.0 * 1024.0);
	}

	struct GpuCacheLookupCounts
	{
		std::uint64_t hits = 0, misses = 0;
	};

	struct EnvironmentGpuResources
	{
		std::uint64_t surface = 0, sizeBytes = 0, overviewBytes = 0;
		GpuPoolWatermark undo, composition;
		GpuCacheLookupCounts undoLookups, compositionLookups;
	};

	struct EnvironmentGpuTransition
	{
		EnvironmentGpuResources before, after;
		struct
		{
			std::uint64_t surface = 0, sizeBytes = 0, undoBytes = 0, compositionBytes = 0, overviewBytes = 0;
			bool pendingRetire = false;
		} released;
		struct { std::optional<double> before, after; } vramMiB;
		std::uint64_t previousSurfaceBytes = 0;
	};
}

namespace Inkeys::Drawing::Draw3::Targets
{
	enum class WhiteboardRoute { Composition, HwndFlip, Win7Sequential, Unavailable, RecreateWithoutRedirectionStyle };

	constexpr WhiteboardRoute SelectWhiteboardRoute(bool flipPlatform, bool compositionAvailable) noexcept
	{
		if (!flipPlatform) return WhiteboardRoute::Win7Sequential;
		return compositionAvailable ? WhiteboardRoute::Composition : WhiteboardRoute::HwndFlip;
	}

	template<class TryCreate>
	WhiteboardRoute CreateWhiteboardRoute(WhiteboardRoute initial, bool noRedirectionBitmap, bool flipPlatform, TryCreate&& tryCreate)
	{
		if (noRedirectionBitmap)
		{
			// 创建期样式不能在已经绑定 DComp 的白板 HWND 上切换。
			if (initial == WhiteboardRoute::Composition && tryCreate(initial)) return initial;
			return WhiteboardRoute::RecreateWithoutRedirectionStyle;
		}
		if (initial == WhiteboardRoute::Win7Sequential)
		{
			if (tryCreate(initial)) return initial;
			if (!flipPlatform) return WhiteboardRoute::Unavailable;
		}
		return tryCreate(WhiteboardRoute::HwndFlip) ? WhiteboardRoute::HwndFlip : WhiteboardRoute::Unavailable;
	}

	enum class TargetPresentationKind { TransparentOverlay, OpaqueWindow };

	struct EnvironmentTarget
	{
		Bridge::Workspace workspace = Bridge::Workspace::Desktop;
		HWND primary = nullptr, auxiliary = nullptr;
		TargetPresentationKind kind = TargetPresentationKind::TransparentOverlay;
		std::uint64_t generation = 0;
	};

	inline bool SameEnvironmentTarget(const EnvironmentTarget& left, const EnvironmentTarget& right) noexcept
	{
		return left.workspace == right.workspace && left.primary == right.primary && left.auxiliary == right.auxiliary
			&& left.kind == right.kind && left.generation == right.generation;
	}

	// 在 Host 的环境锁下发布和领取。领取请求不开放旧代输入，直到新目标提交。
	class WhiteboardRecreationRequest
	{
	public:
		void Publish(const EnvironmentTarget& target) noexcept { suspended_ = target; pending_ = true; }
		std::optional<EnvironmentTarget> Take() noexcept
		{
			if (!std::exchange(pending_, false)) return std::nullopt;
			return suspended_;
		}
		bool Suspended(const EnvironmentTarget& target) const noexcept
		{
			return suspended_.primary && SameEnvironmentTarget(suspended_, target);
		}
	private:
		EnvironmentTarget suspended_{};
		bool pending_ = false;
	};

	class EnvironmentTargetTable
	{
	public:
		bool Register(const EnvironmentTarget& target) noexcept
		{
			if (!target.primary || (target.workspace != Bridge::Workspace::Desktop &&
				target.workspace != Bridge::Workspace::Whiteboard)) return false;
			auto& slot = target.workspace == Bridge::Workspace::Desktop ? desktop_ : whiteboard_;
			if (slot.target && SameEnvironmentTarget(*slot.target, target)) return true;
			if (slot.next && SameEnvironmentTarget(*slot.next, target)) return true;
			if (target.generation <= slot.generation) return false;
			// 活动代继续服务输入和画面，候选仅在 T5b 成功时接替它。
			if (slot.target && SameEnvironmentTarget(*slot.target, active_)) slot.next = target;
			else
			{
				slot.next.reset();
				slot.target = target;
			}
			slot.generation = target.generation;
			if (!active_.primary && target.workspace == Bridge::Workspace::Desktop) return Activate(target);
			return true;
		}

		bool Unregister(const EnvironmentTarget& target) noexcept
		{
			auto& slot = target.workspace == Bridge::Workspace::Whiteboard ? whiteboard_ : desktop_;
			if (DiscardNext(target)) return true;
			if (!slot.target || !SameEnvironmentTarget(*slot.target, target) ||
				SameEnvironmentTarget(active_, target)) return false;
			// 保留最后登记代次，迟到的登记不能复活已经注销的窗口。
			slot.target = std::exchange(slot.next, std::nullopt);
			return true;
		}

		EnvironmentTarget Resolve(Bridge::Workspace workspace) const noexcept
		{
			if (workspace == Bridge::Workspace::Whiteboard && whiteboard_.target) return *whiteboard_.target;
			return desktop_.target.value_or(EnvironmentTarget{});
		}

		EnvironmentTarget Destination(Bridge::Workspace workspace) const noexcept
		{
			const auto& slot = workspace == Bridge::Workspace::Whiteboard && whiteboard_.target ? whiteboard_ : desktop_;
			return slot.next.value_or(slot.target.value_or(EnvironmentTarget{}));
		}

		bool DiscardNext(const EnvironmentTarget& target) noexcept
		{
			auto& slot = target.workspace == Bridge::Workspace::Whiteboard ? whiteboard_ : desktop_;
			if (!slot.next || !SameEnvironmentTarget(*slot.next, target)) return false;
			slot.next.reset();
			return true;
		}

		bool Activate(const EnvironmentTarget& target) noexcept
		{
			if (!target.primary || !SameEnvironmentTarget(Destination(target.workspace), target)) return false;
			auto& slot = target.workspace == Bridge::Workspace::Whiteboard ? whiteboard_ : desktop_;
			slot.target = target;
			slot.next.reset();
			active_ = target;
			return true;
		}

		const EnvironmentTarget& Active() const noexcept { return active_; }

	private:
		struct Slot
		{
			std::optional<EnvironmentTarget> target, next;
			std::uint64_t generation = 0;
		};
		Slot desktop_, whiteboard_;
		EnvironmentTarget active_;
	};

	// active 对象地址稳定，绘制、回执与恢复始终访问它；退休会话只保留旧目标的输出资源。
	template<class Session>
	class PresentationSessions
	{
	public:
		Session& Active() noexcept { return active_; }
		const Session& Active() const noexcept { return active_; }

		template<class... Args>
		bool Create(const EnvironmentTarget& target, Args&&... args)
		{
			if (!target.primary || (target.kind == TargetPresentationKind::OpaqueWindow && target.auxiliary) ||
				retiring_ || SameEnvironmentTarget(active_.Target(), target)) return false;
			Session next;
			if (active_.Target().primary) retiring_.emplace(std::move(active_));
			active_ = std::move(next);
			// 初始化失败也保留候选身份，调用方按该身份清理部分建立的资源。
			return active_.Initialize(target, std::forward<Args>(args)...);
		}

		bool RemoveRetiring() noexcept
		{
			return !retiring_ || Remove(retiring_->Target());
		}

		const Session* Find(const EnvironmentTarget& target) const noexcept
		{
			if (!target.primary) return nullptr;
			if (SameEnvironmentTarget(active_.Target(), target)) return &active_;
			return retiring_ && SameEnvironmentTarget(retiring_->Target(), target) ? &*retiring_ : nullptr;
		}

		unsigned Count(const EnvironmentTarget& target) const noexcept { return Find(target) ? 1u : 0u; }

		bool Restore(const EnvironmentTarget& previous, const EnvironmentTarget& candidate) noexcept
		{
			if (!retiring_ || !SameEnvironmentTarget(retiring_->Target(), previous) ||
				!SameEnvironmentTarget(active_.Target(), candidate) || !active_.ReleaseSession(true, true)) return false;
			active_ = std::move(*retiring_);
			retiring_.reset();
			return true;
		}

		bool Remove(const EnvironmentTarget& target) noexcept
		{
			if (!target.primary) return false;
			if (retiring_ && SameEnvironmentTarget(retiring_->Target(), target))
			{
				// 新目标已复用 renderer，旧目标退休只释放自己的呈现资源。
				if (!retiring_->ReleaseSession(false)) return false;
				retiring_.reset();
				return true;
			}
			return SameEnvironmentTarget(active_.Target(), target) && active_.ReleaseSession(true);
		}

	private:
		Session active_;
		std::optional<Session> retiring_;
	};
}

namespace Inkeys::Drawing::Draw3
{
	using Targets::EnvironmentTarget;
	using Targets::TargetPresentationKind;
	using Targets::SameEnvironmentTarget;
}

namespace Inkeys::Drawing::Draw3::EnvironmentDiagnostics
{
	struct Scene
	{
		std::size_t page = 0; // 日志页号从 1 起，0 表示尚无页身份。
		std::uint64_t viewportRevision = 0, generation = 0;
	};

	struct UnloadCounts
	{
		std::size_t unloaded = 0, unconfirmed = 0, writeFailed = 0, persistenceOff = 0, loading = 0, current = 0;
		bool HasNonCurrent() const noexcept { return unloaded || unconfirmed || writeFailed || persistenceOff || loading; }
	};

	enum class UnloadTrigger { PageTurn, Leave, Receipt };

	inline const char* WorkspaceName(Bridge::Workspace workspace) noexcept
	{
		switch (workspace)
		{
		case Bridge::Workspace::Desktop: return "desktop";
		case Bridge::Workspace::Presentation: return "ppt";
		case Bridge::Workspace::Whiteboard: return "whiteboard";
		}
		return "unknown";
	}

	// 回滚沿用触发回滚的事务阶段，避免把恢复旧窗口误记为向前提交。
	inline const char* ForwardPhase(Retarget::Step step) noexcept
	{
		using enum Retarget::Step;
		switch (step)
		{
		case CloseAdmission: return "T0";
		case SaveOldScene: return "T1";
		case StopOldInput:
		case StartNewInput:
		case PrepareHiddenFrame: return "T2";
		case WaitShown:
		case RequestShownFrame: return "T3";
		case ConfirmFrame: return "T4";
		case WaitWindowReady: return "T5a";
		case Commit:
		case Committed: return "T5b";
		default: return nullptr;
		}
	}

	inline const char* ConfirmationName(Retarget::Confirmation confirmation) noexcept
	{
		switch (confirmation)
		{
		case Retarget::Confirmation::Confirmed: return "confirmed";
		case Retarget::Confirmation::Unconfirmed: return "timedout";
		default: return "failed"; // 在取得上屏证据之前就以失败终止的事务。
		}
	}

	inline const char* ResultName(Retarget::Step step, Retarget::Rollback rollback) noexcept
	{
		if (step == Retarget::Step::Committed) return "committed";
		if (step == Retarget::Step::RolledBack)
		{
			switch (rollback)
			{
			case Retarget::Rollback::A: return "rolledBackA";
			case Retarget::Rollback::B: return "rolledBackB";
			case Retarget::Rollback::C: return "rolledBackC";
			default: break;
			}
		}
		return "safeFailure";
	}

	inline std::array<char, 32> FormatVram(std::optional<double> mib) noexcept
	{
		std::array<char, 32> value{};
		if (mib)
		{
			const auto end = value.data() + value.size() - 1;
			if (std::to_chars(value.data(), end, *mib, std::chars_format::fixed, 2).ec == std::errc{}) return value;
		}
		return {'n', '/', 'a'};
	}

	inline std::array<char, 768> FormatEnvironment(std::uint64_t tx, Scene scene, Bridge::Workspace from,
		Bridge::Workspace to, bool targetChanged, Targets::TargetPresentationKind kind, std::uintptr_t hwnd,
		const char* phase, Retarget::Confirmation confirmation, const EnvironmentGpuTransition& gpu,
		std::uint64_t elapsedMs, Retarget::Step step, Retarget::Rollback rollback) noexcept
	{
		std::array<char, 768> text{};
		const auto& released = gpu.released;
		const auto before = FormatVram(gpu.vramMiB.before), after = FormatVram(gpu.vramMiB.after);
		// 换槽共用窗口和呈现会话，仍报告此次实际丢弃的内容缓存。
		std::array<char, 300> releaseText{};
		if (targetChanged)
			std::snprintf(releaseText.data(), releaseText.size(),
				"surface=%llu,sizeBytes=%llu,undoBytes=%llu,compositionBytes=%llu,overviewBytes=%llu,pendingRetire=%u",
				static_cast<unsigned long long>(released.surface), static_cast<unsigned long long>(released.sizeBytes),
				static_cast<unsigned long long>(released.undoBytes), static_cast<unsigned long long>(released.compositionBytes),
				static_cast<unsigned long long>(released.overviewBytes), unsigned(released.pendingRetire));
		else
			std::snprintf(releaseText.data(), releaseText.size(), "sizeBytes=%llu,undoBytes=%llu,compositionBytes=%llu,overviewBytes=%llu",
				static_cast<unsigned long long>(released.sizeBytes),
				static_cast<unsigned long long>(released.undoBytes), static_cast<unsigned long long>(released.compositionBytes),
				static_cast<unsigned long long>(released.overviewBytes));
		std::snprintf(text.data(), text.size(),
			"[Draw3Diag][environment] tx=%llu page=%zu viewportRevision=%llu generation=%llu "
			"from=%s to=%s targetChanged=%u kind=%s hwnd=0x%llX phase=%s confirm=%s "
			"released={%s} vramMiB={before=%s,after=%s} elapsedMs=%llu result=%s",
			static_cast<unsigned long long>(tx), scene.page, static_cast<unsigned long long>(scene.viewportRevision),
			static_cast<unsigned long long>(scene.generation), WorkspaceName(from), WorkspaceName(to), unsigned(targetChanged),
			kind == Targets::TargetPresentationKind::OpaqueWindow ? "opaqueWindow" : "transparentOverlay",
			static_cast<unsigned long long>(hwnd), phase, ConfirmationName(confirmation), releaseText.data(),
			before.data(), after.data(), static_cast<unsigned long long>(elapsedMs), ResultName(step, rollback));
		return text;
	}

	inline std::array<char, 512> FormatUnload(std::uint64_t tx, Scene scene, Bridge::Workspace workspace,
		UnloadTrigger trigger, const UnloadCounts& counts) noexcept
	{
		std::array<char, 512> text{};
		const char* name = trigger == UnloadTrigger::PageTurn ? "page-turn" : trigger == UnloadTrigger::Leave ? "leave" : "receipt";
		std::snprintf(text.data(), text.size(),
			"[Draw3Diag][unload] tx=%llu page=%zu viewportRevision=%llu generation=%llu env=%s trigger=%s "
			"unloaded=%zu kept={unconfirmed=%zu,writeFailed=%zu,persistenceOff=%zu,loading=%zu,current=%zu}",
			static_cast<unsigned long long>(tx), scene.page, static_cast<unsigned long long>(scene.viewportRevision),
			static_cast<unsigned long long>(scene.generation), WorkspaceName(workspace), name,
			counts.unloaded, counts.unconfirmed, counts.writeFailed, counts.persistenceOff, counts.loading, counts.current);
		return text;
	}
}
