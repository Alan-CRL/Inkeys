#include "IdtMagnification.h"
#include <winuser.h>

#include "IdtConfiguration.h"
#include "IdtDraw.h"
#include "Inkeys/UI/Freeze/Freeze.MagnifierCoordinator.h"
#include "Inkeys/Window/Window.Legacy.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

import Inkeys.UI.Freeze;
import Inkeys.Window;

HWND magnifierWindow, magnifierChild;
Inkeys::Graphics::DibSurface MagnificationBackground;

bool magnificationCreateReady;

shared_mutex MagnificationBackgroundSm;
RECT hostWindowRect;

namespace
{
	using Inkeys::UI::Freeze::MagnifierInternal::Coordinator;
	using Inkeys::UI::Freeze::MagnifierInternal::Request;
	using Inkeys::UI::Freeze::MagnifierInternal::Stage;
	using Inkeys::UI::Freeze::MagnifierInternal::TransactionResult;
	using Inkeys::Window::WindowRole;

	Coordinator magnifierCoordinator;

	[[nodiscard]] const char* StageName(Stage stage) noexcept
	{
		switch (stage)
		{
		case Stage::Applied: return "applied";
		case Stage::Hidden: return "hidden";
		case Stage::Superseded: return "superseded";
		case Stage::Stopped: return "stopped";
		case Stage::InvalidTarget: return "invalid-target";
		case Stage::PrepareHidden: return "prepare-hidden";
		case Stage::Filter: return "filter";
		case Stage::Source: return "source";
		case Stage::Invalidate: return "invalidate";
		case Stage::Redraw: return "redraw";
		case Stage::Reveal: return "reveal";
		case Stage::Conceal: return "conceal";
		}
		return "unknown";
	}

	[[nodiscard]] bool IsCurrentProcessWindow(HWND hwnd) noexcept
	{
		if (!hwnd || !IsWindow(hwnd)) return false;
		DWORD processId = 0;
		return GetWindowThreadProcessId(hwnd, &processId) != 0 &&
			processId == GetCurrentProcessId();
	}

	struct MagnifierTargets
	{
		HWND host = nullptr;
		HWND child = nullptr;
		// 多屏 9：副屏放大镜不占角色槽，经 Window Service 旁表显隐；主放大镜仍按角色。
		bool secondary = false;
		// 副屏放大镜宿主的窗口代次（owner 线程按（宿主, 代次）核对身份）；主放大镜为 0。
		std::uint64_t generation = 0;
		bool operator==(const MagnifierTargets&) const = default;
	};

	[[nodiscard]] MagnifierTargets CurrentTargets() noexcept
	{
		const auto& service = Inkeys::Window::GetService();
		return {
			service.Handle(WindowRole::MagnifierHost),
			service.Handle(WindowRole::MagnifierChild),
		};
	}

	// 多屏 9：定格宿主组 = 主放大镜 + 每个副屏画布对的放大镜（开关关闭或单屏时只有主放大镜）。
	// 副屏放大镜建窗失败时成员为空，事务因组不完整整体拒绝，不会只冻结部分屏。
	[[nodiscard]] std::vector<MagnifierTargets> CurrentTargetGroup()
	{
		std::vector<MagnifierTargets> group{ CurrentTargets() };
		for (const auto& pair : Inkeys::Window::GetService().SecondaryCanvasPairs())
		{
			// 退休中或移屏失败的屏不显示（窗口层也拒绝显示其放大镜），不进入定格组。
			if (pair.retiring || pair.geometryFailed) continue;
			group.push_back({ pair.magnifierHost, pair.magnifierChild, true, pair.magnifierGeneration });
		}
		return group;
	}

	[[nodiscard]] bool AreCurrentTargets(const MagnifierTargets& targets) noexcept
	{
		if (!magnificationCreateReady || !IsCurrentProcessWindow(targets.host) ||
			!IsCurrentProcessWindow(targets.child))
			return false;
		const bool structured = (GetWindowLongPtrW(targets.child, GWL_STYLE) & WS_CHILD) != 0 &&
			GetParent(targets.child) == targets.host;
		// 副屏成员的身份由组一致性检查（CurrentTargetGroup 未变）保证。
		if (targets.secondary) return structured;
		const auto current = CurrentTargets();
		return current.host == targets.host && current.child == targets.child && structured;
	}

	[[nodiscard]] std::vector<HWND> BuildCurrentFilterList()
	{
		static constexpr std::array filterRoles = {
			WindowRole::MagnifierHost,
			WindowRole::DrawpadPresentation,
			WindowRole::Drawpad,
			WindowRole::PptBottomLeft,
			WindowRole::PptBottomRight,
			WindowRole::PptMiddleLeft,
			WindowRole::PptMiddleRight,
			WindowRole::Bar,
			WindowRole::Setting,
		};
		static_assert(filterRoles.size() == 9);

		const auto& service = Inkeys::Window::GetService();
		std::vector<HWND> candidates(filterRoles.size());
		for (std::size_t index = 0; index < filterRoles.size(); ++index)
			candidates[index] = service.Handle(filterRoles[index]);
		// 多屏 5/9：副屏画布窗口对与各屏放大镜宿主同样属于本进程覆盖层，定格取景时一并排除。
		for (const auto& pair : service.SecondaryCanvasPairs())
		{
			candidates.push_back(pair.presentation);
			candidates.push_back(pair.drawpad);
			candidates.push_back(pair.magnifierHost);
		}

		return Inkeys::UI::Freeze::MagnifierInternal::BuildFilterList<HWND>(
			std::span<const HWND>(candidates), GetCurrentProcessId(),
			[](HWND hwnd) noexcept { return IsWindow(hwnd) != FALSE; },
			[](HWND hwnd) noexcept -> std::uint32_t
			{
				DWORD processId = 0;
				return GetWindowThreadProcessId(hwnd, &processId) ? processId : 0;
			},
			[](HWND hwnd) noexcept
			{
				return (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) != 0;
			});
	}

	// 多屏 9：一次定格事务内全部成员共享的状态：开始时的宿主组，以及整组共用的过滤表（只建一次，揭开前复核）。
	struct MagnifierTransaction
	{
		std::vector<MagnifierTargets> group;
		std::vector<HWND> filter;
		bool filterBuilt = false;
	};

	// 与原写法同为“右边减 1、底边为宿主底边（宿主已比屏幕少 1 像素）”。
	[[nodiscard]] std::optional<RECT> SourceRectFor(HWND host) noexcept
	{
		RECT rect{};
		if (!host || !GetWindowRect(host, &rect)) return std::nullopt;
		return RECT{ rect.left, rect.top, rect.right - 1, rect.bottom };
	}

	class Win32MagnifierOperations
	{
	public:
		Win32MagnifierOperations(MagnifierTargets targets, std::shared_ptr<MagnifierTransaction> transaction) noexcept
			: targets_(targets), transaction_(std::move(transaction))
		{
		}

		// 身份仍有效，且已提交源矩形时宿主没有移屏或改尺寸（否则揭开前撤回，不显示旧区域）。
		[[nodiscard]] bool TargetsCurrent() const noexcept
		{
			if (!AreCurrentTargets(targets_)) return false;
			if (!submitted_) return true;
			const auto current = SourceRectFor(targets_.host);
			return current && EqualRect(&*current, &*submitted_);
		}

		[[nodiscard]] bool PrepareHidden() noexcept
		{
			auto& service = Inkeys::Window::GetService();
			if (targets_.secondary)
			{
				// 副屏放大镜的透明度、显示都在窗口 owner 线程执行并先核对（宿主, 代次）。
				return Step([](HWND host, HWND) { return SetLayeredWindowAttributes(host, 0, 0, LWA_ALPHA) != FALSE; })
					&& service.SetSecondaryMagnifierVisible(targets_.host, targets_.generation, true) && TargetsCurrent()
					&& IsWindowVisible(targets_.host) && IsWindowVisible(targets_.child);
			}
			if (!SetLayeredWindowAttributes(targets_.host, 0, 0, LWA_ALPHA))
				return false;
			const bool hostShown = service.Show(WindowRole::MagnifierHost);
			const bool childShown = service.Show(WindowRole::MagnifierChild);
			return hostShown && childShown && TargetsCurrent() &&
				IsWindowVisible(targets_.host) && IsWindowVisible(targets_.child);
		}

		[[nodiscard]] bool SubmitFilter() noexcept
		{
			// 整组共用一份过滤表：第一次提交时从 Window Service 重建，之后各成员沿用；组一致性检查在源矩形与揭开前复核它。
			try
			{
				if (!transaction_) return false;
				if (!transaction_->filterBuilt)
				{
					transaction_->filter = BuildCurrentFilterList();
					transaction_->filterBuilt = true;
				}
				if (targets_.secondary)
					return Step([filter = transaction_->filter](HWND, HWND child) mutable
					{
						return MagSetWindowFilterList(child, MW_FILTERMODE_EXCLUDE,
							static_cast<int>(filter.size()), filter.data()) != FALSE;
					});
				return MagSetWindowFilterList(targets_.child, MW_FILTERMODE_EXCLUDE,
					static_cast<int>(transaction_->filter.size()), transaction_->filter.data()) != FALSE;
			}
			catch (...) { return false; }
		}

		[[nodiscard]] bool SubmitSource() noexcept
		{
			// 多屏 2/9：源矩形取放大镜宿主当前所在屏的范围（放映时随主画布对到放映屏，副屏宿主覆盖各自所在屏）。
			// 记下实际提交的矩形，之后的一致性检查据此发现移屏或改尺寸。
			if (targets_.secondary)
			{
				try
				{
					auto submitted = std::make_shared<std::optional<RECT>>();
					if (!Step([submitted](HWND host, HWND child)
						{
							const auto source = SourceRectFor(host);
							if (!source || !MagSetWindowSource(child, *source)) return false;
							*submitted = source;
							return true;
						}) || !*submitted) return false;
					submitted_ = *submitted;
					return true;
				}
				catch (...) { return false; }
			}
			const auto source = SourceRectFor(targets_.host);
			const RECT sourceRect = source ? *source
				: RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN) - 1, GetSystemMetrics(SM_CYSCREEN) - 1 };
			if (!MagSetWindowSource(targets_.child, sourceRect)) return false;
			if (source) submitted_ = sourceRect;
			return true;
		}

		[[nodiscard]] bool Invalidate() noexcept
		{
			if (targets_.secondary)
				return Step([](HWND, HWND child) { return InvalidateRect(child, nullptr, TRUE) != FALSE; });
			return InvalidateRect(targets_.child, nullptr, TRUE) != FALSE;
		}

		[[nodiscard]] bool Redraw() noexcept
		{
			if (targets_.secondary)
				return Step([](HWND, HWND child)
					{ return RedrawWindow(child, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN) != FALSE; });
			return RedrawWindow(targets_.child, nullptr, nullptr,
				RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN) != FALSE;
		}

		[[nodiscard]] bool Reveal() noexcept
		{
			if (targets_.secondary)
				return Step([](HWND host, HWND) { return SetLayeredWindowAttributes(host, 0, 255, LWA_ALPHA) != FALSE; });
			return SetLayeredWindowAttributes(
				targets_.host, 0, 255, LWA_ALPHA) != FALSE;
		}

		[[nodiscard]] bool Conceal() noexcept
		{
			auto& service = Inkeys::Window::GetService();
			if (targets_.secondary)
			{
				// 宿主已随画布对退休（窗口已销毁）时不会再有旧帧。
				if (!targets_.host || !IsWindow(targets_.host) || SecondaryRetired())
				{
					cleanupComplete_ = true;
					return true;
				}
				const bool alphaHidden = Step([](HWND host, HWND) { return SetLayeredWindowAttributes(host, 0, 0, LWA_ALPHA) != FALSE; });
				const bool windowHidden = service.SetSecondaryMagnifierVisible(targets_.host, targets_.generation, false);
				cleanupComplete_ = alphaHidden && windowHidden;
				return alphaHidden || windowHidden || SecondaryRetired();
			}
			const bool alphaHidden = !IsWindow(targets_.host) ||
				SetLayeredWindowAttributes(targets_.host, 0, 0, LWA_ALPHA) != FALSE;
			const bool childHidden = !targets_.child ||
				service.Handle(WindowRole::MagnifierChild) != targets_.child ||
				service.Hide(WindowRole::MagnifierChild);
			const bool hostHidden = !targets_.host ||
				service.Handle(WindowRole::MagnifierHost) != targets_.host ||
				service.Hide(WindowRole::MagnifierHost);
			cleanupComplete_ = alphaHidden && childHidden && hostHidden;
			// alpha=0 或 Host 已隐藏任一成立，就不会把旧帧留在桌面上。
			return alphaHidden || !IsWindow(targets_.host) ||
				!IsWindowVisible(targets_.host);
		}

		[[nodiscard]] bool CleanupComplete() const noexcept
		{
			return cleanupComplete_;
		}

		[[nodiscard]] HWND Host() const noexcept { return targets_.host; }
		[[nodiscard]] HWND Child() const noexcept { return targets_.child; }

	private:
		// 副屏成员的每一步都在窗口 owner 线程执行，执行前核对（宿主, 代次）；身份不符时不执行并失败。
		template <typename Operation>
		[[nodiscard]] bool Step(Operation operation) const noexcept
		{
			try { return Inkeys::Window::GetService().RunSecondaryMagnifierStep(targets_.host, targets_.generation, std::move(operation)); }
			catch (...) { return false; }
		}
		// 当前快照里已没有这组（宿主, 代次）：窗口随画布对退休或重建，旧帧已随原窗口销毁。
		[[nodiscard]] bool SecondaryRetired() const noexcept
		{
			try
			{
				const auto pairs = Inkeys::Window::GetService().SecondaryCanvasPairs();
				return std::none_of(pairs.begin(), pairs.end(), [&](const Inkeys::Window::SecondaryCanvasPair& pair)
					{ return pair.magnifierHost == targets_.host && pair.magnifierGeneration == targets_.generation; });
			}
			catch (...) { return false; }
		}

		MagnifierTargets targets_{};
		std::shared_ptr<MagnifierTransaction> transaction_;
		std::optional<RECT> submitted_;
		bool cleanupComplete_ = true;
	};

	// 多屏 9：组一致性——宿主组（拓扑、各屏宿主与代次）未变，且已提交的过滤表仍与当前应排除的窗口集合一致。
	struct TargetGroupCurrent
	{
		std::shared_ptr<MagnifierTransaction> transaction;
		[[nodiscard]] bool operator()() const noexcept
		{
			if (!transaction) return false;
			try
			{
				return CurrentTargetGroup() == transaction->group
					&& (!transaction->filterBuilt || BuildCurrentFilterList() == transaction->filter);
			}
			catch (...) { return false; }
		}
	};
	using MagnifierGroupOperations = Inkeys::UI::Freeze::MagnifierInternal::GroupOperations<
		Win32MagnifierOperations, TargetGroupCurrent>;

	// 只在协调线程构造。分配失败时得到空组：空组不能显示（一致性检查为假），撤下由最近一次显示成功的组负责。
	[[nodiscard]] MagnifierGroupOperations MakeGroupOperations() noexcept
	{
		std::shared_ptr<MagnifierTransaction> transaction;
		std::vector<Win32MagnifierOperations> members;
		try
		{
			transaction = std::make_shared<MagnifierTransaction>();
			transaction->group = CurrentTargetGroup();
			members.reserve(transaction->group.size());
			for (const auto& targets : transaction->group) members.emplace_back(targets, transaction);
		}
		catch (...) { members.clear(); }
		return MagnifierGroupOperations(std::move(members), TargetGroupCurrent{ std::move(transaction) });
	}

	// 多屏 9：撤下要等每个成员确认（透明、隐藏或窗口已退休）才算完成。未确认时每 250 ms 重试（副屏成员经窗口 owner 线程执行），
	// 期间有更新的请求或协调器停止就交还调用方。lastShown 是最近一次显示成功的组：本次组为空（分配失败）时也能撤下它。
	[[nodiscard]] bool ConcealConfirmed(MagnifierGroupOperations& operations,
		std::optional<MagnifierGroupOperations>& lastShown, Request request) noexcept
	{
		for (;;)
		{
			bool concealed = operations.Conceal();
			if (lastShown) concealed = lastShown->Conceal() && concealed;
			if (concealed)
			{
				lastShown.reset();
				return true;
			}
			if (magnifierCoordinator.WaitNewerOrStop(request.revision, std::chrono::milliseconds(250))) return false;
		}
	}

	[[nodiscard]] TransactionResult UpdateMagWindow(
		Request request, MagnifierGroupOperations& operations) noexcept
	{
		return Inkeys::UI::Freeze::MagnifierInternal::ExecutePresent(
			magnifierCoordinator, request, operations);
	}

	void PublishFreezeState(Inkeys::UI::Freeze::StateSnapshot snapshot) noexcept
	{
		magnifierCoordinator.Publish({ snapshot.revision, snapshot.active });
	}

	void LogFailure(Stage stage, Request request,
		const MagnifierGroupOperations& operations,
		std::optional<Stage>& continuousFailure)
	{
		if (continuousFailure && *continuousFailure == stage) return;
		continuousFailure = stage;
		const auto& members = operations.Members();
		Inkeys::Log::Error(Inkeys::Log::Module::Magnifier,
			"定格更新失败 stage={} request={} host=0x{:X} child=0x{:X} monitors={}",
			StageName(stage), request.revision,
			reinterpret_cast<std::uintptr_t>(members.empty() ? nullptr : members.front().Host()),
			reinterpret_cast<std::uintptr_t>(members.empty() ? nullptr : members.front().Child()),
			members.size());
	}

	void LogRecovery(Request request, std::optional<Stage>& continuousFailure)
	{
		if (!continuousFailure) return;
		Inkeys::Log::Info(Inkeys::Log::Module::Magnifier,
			"定格更新已恢复并提交 request={}",
			request.revision);
		continuousFailure.reset();
	}
}

LRESULT CALLBACK MagnifierHostWindowWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	return DefWindowProc(hwnd, uMsg, wParam, lParam);
}

bool PrepareMagnifierWindow()
{
	// Window Service 启动回退会销毁并重建整组窗口，新生命周期不能继承旧 stop。
	magnifierCoordinator.Reset();
	magnificationCreateReady = false;
	// Magnification.dll 为延迟导入（WinPE/Wine 可能没有）：只从 System32 加载，并在进程生命周期内保留该模块，
	// 使随后的延迟加载按模块名命中这份系统 DLL，而不是按搜索顺序加载程序目录中的同名文件。
	static const HMODULE hMagDll = []() noexcept -> HMODULE
	{
		wchar_t path[MAX_PATH]{};
		const UINT length = GetSystemDirectoryW(path, MAX_PATH);
		if (length == 0 || length >= MAX_PATH) return nullptr;
		if (wcscat_s(path, L"\\Magnification.dll") != 0) return nullptr;
		return LoadLibraryW(path);
	}();
	if (hMagDll == NULL)
	{
		Inkeys::Log::Warn(Inkeys::Log::Module::Magnifier, "本机缺少 Magnification.dll，定格等相关功能将被禁用。");
		return false;
	}

	HMODULE hNtdll = ::GetModuleHandleW(L"ntdll.dll");
	if (hNtdll && GetProcAddress(hNtdll, "wine_get_version") != nullptr)
	{
		Inkeys::Log::Warn(Inkeys::Log::Module::Magnifier, "本机为 Wine 环境，不支持 Magnification.dll 相关功能，定格等相关功能将被禁用。");
		return false;
	}

	if (!MagInitialize())
	{
		Inkeys::Log::Error(Inkeys::Log::Module::Magnifier, "初始化 MagInitialize 失败");
		return false;
	}
	return true;
}

void MagnifierHostCreated(HWND hwnd)
{
	magnifierWindow = hwnd;
	if (!SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA))
		Inkeys::Log::Error(Inkeys::Log::Module::Magnifier, "初始化 Host 透明度失败");
}

void MagnifierChildCreated(HWND hwnd)
{
	magnifierChild = hwnd;
	MAGTRANSFORM matrix{};
	matrix.v[0][0] = 1.0f;
	matrix.v[1][1] = 1.0f;
	matrix.v[2][2] = 1.0f;
	if (!MagSetWindowTransform(hwnd, &matrix))
	{
		Inkeys::Log::Error(Inkeys::Log::Module::Magnifier, "设置放大倍数矩阵失败");
		return;
	}

	MAGCOLOREFFECT effect = { {
		{ 1.0f, 0.0f, 0.0f, 0.0f, 0.0f },
		{ 0.0f, 1.0f, 0.0f, 0.0f, 0.0f },
		{ 0.0f, 0.0f, 1.0f, 0.0f, 0.0f },
		{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f },
		{ 0.0f, 0.0f, 0.0f, 0.0f, 1.0f }
	} };
	if (!MagSetColorEffect(hwnd, &effect))
	{
		Inkeys::Log::Error(Inkeys::Log::Module::Magnifier, "设置颜色矩阵失败");
		return;
	}
	magnificationCreateReady = true;
	Inkeys::Log::Info(Inkeys::Log::Module::Magnifier, "Magnifier 资源准备完成");
}

void SecondaryMagnifierHostCreated(HWND hwnd)
{
	// 多屏 9：副屏放大镜宿主与主宿主一样以 alpha 0 起步；不改主放大镜的全局句柄与就绪状态。
	if (!SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA))
		throw std::runtime_error("secondary magnifier host alpha");
}

void SecondaryMagnifierChildCreated(HWND hwnd)
{
	// 多屏 9：与主控件相同的 1:1 变换与恒等颜色矩阵；失败时抛出，Window Service 撤回这组放大镜窗口。
	MAGTRANSFORM matrix{};
	matrix.v[0][0] = 1.0f;
	matrix.v[1][1] = 1.0f;
	matrix.v[2][2] = 1.0f;
	MAGCOLOREFFECT effect = { {
		{ 1.0f, 0.0f, 0.0f, 0.0f, 0.0f },
		{ 0.0f, 1.0f, 0.0f, 0.0f, 0.0f },
		{ 0.0f, 0.0f, 1.0f, 0.0f, 0.0f },
		{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f },
		{ 0.0f, 0.0f, 0.0f, 0.0f, 1.0f }
	} };
	if (!MagSetWindowTransform(hwnd, &matrix) || !MagSetColorEffect(hwnd, &effect))
		throw std::runtime_error("secondary magnifier child transform");
}

void StopMagnifierCoordinator() noexcept
{
	magnifierCoordinator.Stop();
}

void ShutdownMagnifierWindow()
{
	StopMagnifierCoordinator();
	magnificationCreateReady = false;
	Inkeys::UI::Freeze::SetSupported(false);
	magnifierChild = nullptr;
	magnifierWindow = nullptr;
	MagUninitialize();
}

void MagnifierThread()
{
	Inkeys::Log::Info(Inkeys::Log::Module::Magnifier, "定格请求协调器启动");
	Inkeys::UI::Freeze::SetStateObserver(&PublishFreezeState);
	std::optional<Stage> continuousFailure;
	// 多屏 9：最近一次显示成功的宿主组，撤下时与本次组一起处理。
	std::optional<MagnifierGroupOperations> lastShown;

	while (const std::optional<Request> next = magnifierCoordinator.WaitNext())
	{
		const Request request = *next;
		// 多屏 9：每个请求对当前宿主组整体执行；任一屏失败全部撤下并撤销本次定格。
		MagnifierGroupOperations operations = MakeGroupOperations();
		if (!request.active)
		{
			// 撤下确认之前不提交本请求，旧帧不会因一次失败而留在屏上。
			const bool concealed = ConcealConfirmed(operations, lastShown, request);
			magnifierCoordinator.CompleteWithoutApply(request, concealed);
			if (!concealed || !operations.CleanupComplete())
				LogFailure(Stage::Conceal, request, operations, continuousFailure);
			continue;
		}

		TransactionResult result = UpdateMagWindow(request, operations);
		if (result.stage == Stage::Applied)
		{
			if (magnifierCoordinator.CommitApplied(request))
			{
				LogRecovery(request, continuousFailure);
				Inkeys::Log::Info(Inkeys::Log::Module::Magnifier,
					"定格更新与显示已提交 request={}",
					request.revision);
				lastShown.reset();
				lastShown.emplace(std::move(operations));
				continue;
			}
			result = {
				magnifierCoordinator.IsStopped() ? Stage::Stopped : Stage::Superseded,
				operations.Conceal(),
			};
		}

		// 失败或被取代：本次组与上次显示的组都确认撤下后才提交（有更新的请求时交给它）。
		if (!result.concealed || lastShown) result.concealed = ConcealConfirmed(operations, lastShown, request);
		magnifierCoordinator.CompleteWithoutApply(request, result.concealed);
		if (!operations.CleanupComplete())
			LogFailure(Stage::Conceal, request, operations, continuousFailure);
		if (result.stage == Stage::Superseded || result.stage == Stage::Stopped)
			continue;

		LogFailure(result.stage, request, operations, continuousFailure);
		// 仅撤销仍对应本次失败的用户状态，不能用 Toggle 反向开启较新的请求。
		(void)Inkeys::UI::Freeze::DeactivateIfRevision(request.revision);
	}

	Inkeys::UI::Freeze::SetStateObserver(nullptr);
	MagnifierGroupOperations operations = MakeGroupOperations();
	// 协调器已停止：有限重试几次撤下（窗口服务在本线程 join 之后才停止）。
	for (int attempt = 0; attempt < 4; ++attempt)
	{
		bool concealed = operations.Conceal();
		if (lastShown) concealed = lastShown->Conceal() && concealed;
		if (concealed) break;
		Sleep(100);
	}
	Inkeys::Log::Info(Inkeys::Log::Module::Magnifier, "定格请求协调器停止");
}

bool MagnifierGroupIdleAndConcealed() noexcept
{
	return magnifierCoordinator.IdleAndConcealed();
}
