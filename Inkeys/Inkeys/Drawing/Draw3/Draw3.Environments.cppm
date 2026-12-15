module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "Draw3.CanvasFrameView.h"
#include "Draw3.DeviceJournal.h"
#include "Draw3.DiagnosticOutput.h"
#include "Draw3.EnvironmentTarget.h"
#include "Draw3.HapticRequest.h"
#include "Draw3.HiddenWindowTest.h"
#include "Draw3.PresentationLayers.h"
#include "Draw3.SpeedEraser.h"
#include "../../../../inkStrokeModelerTest/draw3/shape_interaction.h"

export module Inkeys.Drawing.Draw3.environments;

import Inkeys.Drawing.Draw3.background;
import Inkeys.Drawing.Draw3.canvas_command;
import Inkeys.Drawing.Draw3.contact_input;
import Inkeys.Drawing.Draw3.desktop_ink_snapshots;
import Inkeys.Drawing.Draw3.ink_document;
import Inkeys.Drawing.Draw3.ink_history;
import Inkeys.Drawing.Draw3.paged_ink_store;
import Inkeys.Drawing.Draw3.shape_recognition;

export namespace Inkeys::Drawing::Draw3
{
	struct ClearRedoContinuation;

	struct CanvasPageRuntimeState
	{
		CanvasRuntimeHistory history;
		// 图形识别只旁挂最近六笔的来源快照，不写入文档。
		std::array<ShapeStrokeProvenance, CV::kMaximumShapeStrokeCount> shapeRecognitionProvenance = {};
		std::size_t shapeRecognitionProvenanceCount = 0;
		draw3::shapes::RevisionAllocator shapeRevisionAllocator;
		std::vector<CanvasOperation> operations;
		std::vector<uint64_t> appendOperationSequences;
		size_t operationCursor = 0, operationFloor = 0;
		bool operationsInitialized = false;
		std::uint64_t rasterState = 0;
		std::vector<std::uint64_t> beforeStates;
		std::vector<std::uint64_t> afterStates;
		// 普通导入内容可作为不可撤根；Clear 恢复则从零开始，允许逐笔撤空。
		std::size_t undoFloor = 0;
		std::uint32_t intervalOrdinal = 0;
		bool intervalLoadPending = false;
		bool previousClearUndoAvailable = true; // 跨 Clear 恢复成功后消费，阻止进入更早画布。
		bool clearRedoAvailable = false; // 仅Clear撤销恢复后有效，新笔迹提交会取消。
		uint64_t clearOperationSequence = 0;
		std::optional<draw3::uink::Draw3UInkCanvasSnapshot> boundaryFallback;
		// 只在跨最近 Clear 撤销后保留后继 CPU 分支，不保存 GPU 后像。
		std::shared_ptr<ClearRedoContinuation> clearRedoContinuation;
		std::shared_ptr<ClearRedoContinuation> clearUndoHistory; // 最近 Clear 的完整操作历史；只保留一层。
		// 多屏 4：本运行态所属的设备；同页其他屏的运行态暂存在 inactiveDevices（按屏切换，见 SwitchPageDevice）。
		// 页级跨屏撤回顺序与分组由 pageJournal 共享，切换设备时不随之交换。单屏时设备恒为默认设备键、暂存为空。
		std::uint64_t device = 0;
		std::vector<std::pair<std::uint64_t, CanvasPageRuntimeState>> inactiveDevices;
		std::shared_ptr<PageDeviceJournal> pageJournal;
	};

	// 把同页运行态切换到设备 target：当前运行态进暂存，target 的暂存运行态（没有则新建空运行态）换到原位。
	// 暂存与页级 journal 留在“当前”运行态上；调用方须保证切换期间没有引用指向运行态内部。
	inline bool SwitchPageDevice(CanvasPageRuntimeState& runtime, DeviceKey target)
	{
		if (runtime.device == target.Value()) return false;
		// 目标设备尚未暂存时先预留一个位置：移走暂存后的交换不再扩容；交换仍失败时把暂存放回，不丢其他屏的运行态。
		// 目标已在暂存里（含回滚切回原设备）时是原位交换，不预留，回滚路径不会因分配失败中断。
		if (std::none_of(runtime.inactiveDevices.begin(), runtime.inactiveDevices.end(),
			[&](const auto& entry) { return entry.first == target.Value(); }))
			runtime.inactiveDevices.reserve(runtime.inactiveDevices.size() + 1);
		auto stash = std::move(runtime.inactiveDevices);
		runtime.inactiveDevices.clear();
		auto journal = runtime.pageJournal;
		std::uint64_t device = runtime.device;
		try
		{
			(void)SwitchDeviceState(runtime, device, stash, target.Value(), [] { return CanvasPageRuntimeState{}; });
		}
		catch (...)
		{
			runtime.inactiveDevices = std::move(stash);
			throw;
		}
		runtime.device = device;
		runtime.inactiveDevices = std::move(stash);
		runtime.pageJournal = std::move(journal);
		return true;
	}

	struct ClearRedoContinuation
	{
		InkPage page;
		CanvasPageRuntimeState runtime;
	};

	struct WhiteboardLoadVersion
	{
		uint64_t revision = 0;
		std::optional<PagedInkBoundaryIdentity> boundary;
	};

	struct WhiteboardPageState
	{
		uint64_t revision = 0;
		std::optional<uint64_t> confirmedRevision;
		std::optional<PagedInkBoundaryIdentity> confirmedBoundary;
		std::optional<WhiteboardLoadVersion> pendingLoadVersion;
		uint64_t boundaryGeneration = 0;
		std::optional<PagedInkBoundaryIdentity> previousIntervalOnDisk;
		std::optional<uint64_t> clearRevision;
		size_t pendingWrites = 0;
		bool clearQueued = false;
		bool saveRequestedWhileWriting = false, fullAfterClearRetry = false;
		bool unloadSaveRequested = false;
		std::optional<uint64_t> fullQueuedRevision, confirmedFullRevision;
		PageUnloadResult lastUnloadResult = PageUnloadResult::KeepUnconfirmed;
		bool cold = false, failed = false, degraded = false;
		// 多屏 8：读回的副屏设备画布没能完整装回：之后不做整页写入（否则会把盘上的副屏画布写空），页保持原样待重读。
		bool devicesIncomplete = false;

		bool Dirty() const noexcept { return revision != confirmedRevision.value_or(0); }
	};

	struct DesktopClearRecovery
	{
		std::shared_ptr<const draw3::uink::Draw3UInkCanvasSnapshot> canvas;
		DesktopInkRecoveryRegistration registration;
		std::optional<draw3::uink::UInkGuid> saveRequestId;
		std::optional<draw3::uink::UInkGuid> loadRequestId;
		bool diskReady = false, saveFailed = false, loadCanceled = false;
		InkGuid pageGuid;
		std::uint64_t clearGeneration = 0;
		std::uint64_t loadHistoryRevision = 0;
		std::size_t loadUndoFloor = 0;
		// 多屏 8：Clear 时一并清掉的隐藏页，撤回 Clear 时随页恢复。
		std::vector<DesktopInkHiddenDisplay> hidden;
		// 多屏 8：保存 Clear 留档时的布局；旧格式（单画布）留档读回时据此重排到当前布局。
		std::shared_ptr<const DesktopInkDisplayLayout> archiveLayout;
	};

	enum class PresentationPageResidency { Resident, Cold, Loading, Failed };

	struct PresentationPageState
	{
		uint64_t revision = 0;
		std::optional<uint64_t> confirmedRevision;
		std::optional<PagedInkBoundaryIdentity> confirmedBoundary;
		uint64_t boundaryGeneration = 0;
		std::optional<PagedInkBoundaryIdentity> previousIntervalOnDisk;
		std::optional<uint64_t> clearRevision;
		std::optional<uint64_t> fullQueuedRevision;
		size_t pendingWrites = 0;
		bool saveRequestedWhileWriting = false, fullAfterClearRetry = false;
		bool degraded = false;
		std::optional<PagedInkPageMetadata> metadata;
		PresentationPageResidency residency = PresentationPageResidency::Resident;
		uint64_t pageLoadGeneration = 0;
		uint64_t loadSession = 0, loadTargetRevision = 0, loadBindingRevision = 0, loadRevision = 0;
		bool unloadRequested = false, unloadWriteFailed = false;
		std::optional<uint64_t> unloadConfirmedRevision;
		std::optional<PageUnloadResult> lastUnloadResult;
		uint64_t previousLoadGeneration = 0, previousLoadSession = 0;
		std::optional<PagedInkBoundaryIdentity> previousLoadBoundary;

		bool Dirty() const noexcept { return revision != confirmedRevision.value_or(0); }
		void StartRead(const Bridge::PresentationTarget& target) noexcept
		{
			++pageLoadGeneration;
			loadSession = target.sessionRevision;
			loadTargetRevision = target.targetRevision;
			loadBindingRevision = target.bindingRevision;
			loadRevision = revision;
			residency = PresentationPageResidency::Loading;
		}

		void CancelRead() noexcept
		{
			if (residency == PresentationPageResidency::Loading) residency = PresentationPageResidency::Cold;
		}

		bool MatchesRead(const Bridge::PresentationTarget& target, uint64_t slotGeneration,
			const InkGuid& guid, const PagedInkRequestIdentity& id) const noexcept
		{
			return residency == PresentationPageResidency::Loading && id.kind == PagedInkRequestKind::Load &&
				!id.presentationSession && id.slotGeneration == slotGeneration && id.pageGuid.Bytes() == guid.Bytes() &&
				id.loadGeneration == pageLoadGeneration && loadSession == target.sessionRevision &&
				loadBindingRevision == target.bindingRevision && loadTargetRevision == target.targetRevision &&
				loadRevision == revision && metadata &&
				metadata->binding == (target.bindingMode == Bridge::SlideBindingMode::StableSlideId ? 0 : 1);
		}

		bool MustPersist() const noexcept { return revision != 0 || confirmedRevision.has_value() || pendingWrites != 0; }
	};

	struct RetainedPresentationPage
	{
		std::optional<int32_t> slideId;
		InkPage page;
		CanvasPageRuntimeState runtime;
		PresentationPageState storage;
	};
	using RetainedPresentationSlides = std::vector<RetainedPresentationPage>;

	struct DrawingDocumentSlot
	{
		std::optional<InkCanvasCollection> document;
		std::vector<CanvasPageRuntimeState> pageRuntimeStates;
		RetainedPresentationSlides retainedSlides;
		std::size_t currentPageIndex = 0;
		std::optional<Bridge::PresentationTarget> presentationTarget;
		std::vector<PresentationPageState> presentationPages;
		PagedInkStore* presentationStore = nullptr;
		bool persistenceInitialized = false;
		bool emptyLaneVerified = false;
		bool loadPending = false;
		std::uint64_t slotGeneration = 0;
	};

	struct PresentationLaneKey
	{
		Bridge::PresentationKey key;
		Bridge::SlideBindingMode bindingMode =
			Bridge::SlideBindingMode::PageIndexFallback;
		friend auto operator<=>(const PresentationLaneKey&,
			const PresentationLaneKey&) noexcept = default;
	};

	using PresentationParkedSlots = std::map<PresentationLaneKey,
		DrawingDocumentSlot>;

	// 视口始终为整数设备像素（C2a S5）：按“半像素向上”取整，平移不变，负坐标与正坐标对称。
	float RoundCanvasViewportCoordinate(float value) noexcept
	{
		return std::isfinite(value) ? std::floor(value + 0.5f) : value;
	}

	template<class AllocateToken>
	auto MaterializeCanvasPage(const draw3::uink::Draw3UInkCanvasSnapshot& source,
		bool importedUndoRoot, AllocateToken&& allocateRasterStateToken, double* footprintMs = nullptr, double (*clockNow)() = nullptr)
		-> std::optional<std::pair<InkPage, CanvasPageRuntimeState>>
	{
		InkPage page(InkGuid(source.pageGuid.Bytes()));
		// 旧版本可能留下小数视口：载入时取整（C2a S5，视口始终为整数设备像素）。
		InkCanvas* canvas = page.GetOrCreateCanvas(kDefaultDeviceKey,
			{ RoundCanvasViewportCoordinate(source.viewport.x), RoundCanvasViewportCoordinate(source.viewport.y),
				source.viewport.scale });
		if (!canvas) return std::nullopt;
		CanvasPageRuntimeState runtime;
		runtime.rasterState = allocateRasterStateToken();
		runtime.intervalOrdinal = source.intervalOrdinal;
		for (const auto& sourceStroke : source.strokes)
		{
			StoredInkType inkType;
			switch (sourceStroke.style.kind)
			{
			case draw3::uink::Draw3UInkStrokeKind::Pen:
				inkType = StoredInkType::Pen; break;
			case draw3::uink::Draw3UInkStrokeKind::Highlighter:
				inkType = StoredInkType::Highlighter; break;
			case draw3::uink::Draw3UInkStrokeKind::Eraser:
				inkType = StoredInkType::Eraser; break;
			case draw3::uink::Draw3UInkStrokeKind::SolidLine:
				inkType = StoredInkType::SolidLine; break;
			case draw3::uink::Draw3UInkStrokeKind::DashedLine:
				inkType = StoredInkType::DashedLine; break;
			case draw3::uink::Draw3UInkStrokeKind::OutlineRectangle:
				inkType = StoredInkType::OutlineRectangle; break;
			case draw3::uink::Draw3UInkStrokeKind::FilledRectangle:
				inkType = StoredInkType::FilledRectangle; break;
			case draw3::uink::Draw3UInkStrokeKind::Shape:
				inkType = StoredInkType::Shape; break;
			default: return std::nullopt;
			}
			std::vector<StoredInkPoint> points;
			for (const auto& point : sourceStroke.points)
				points.push_back({ point.x, point.y, point.width });
			const auto strokeIndex = canvas->AppendStroke(InkStroke({ inkType,
				sourceStroke.style.fallbackRgb, sourceStroke.style.opacity,
				static_cast<std::uint16_t>(sourceStroke.style.texture),
				static_cast<EraserShape>(sourceStroke.style.eraserShape) },
				std::move(points), std::nullopt, sourceStroke.shape, sourceStroke.renderOnlyWhenLatest));
			if (!strokeIndex) return std::nullopt;
			const double footprintStart = footprintMs && clockNow ? clockNow() : 0.0;
			const auto footprint = BuildStrokeTileFootprint(
				canvas->Strokes()[*strokeIndex]);
			if (footprintMs && clockNow) *footprintMs += clockNow() - footprintStart;
			if (!footprint) return std::nullopt;
			// INK-15：带标记的原稿作为条件项追加；其后的未标记项按 history 规则把它隐藏，与会话内纠正一致。
			const auto item = runtime.history.AppendStroke(
				*strokeIndex, *footprint, true, sourceStroke.renderOnlyWhenLatest);
			if (!item || item->index != runtime.beforeStates.size())
				return std::nullopt;
			const uint64_t before = runtime.rasterState;
			const uint64_t after = allocateRasterStateToken();
			runtime.beforeStates.push_back(before);
			runtime.afterStates.push_back(after);
			runtime.rasterState = after;
		}
		if (importedUndoRoot) runtime.undoFloor = runtime.history.Items().size();
		return std::pair<InkPage, CanvasPageRuntimeState>(
			std::move(page), std::move(runtime));
	}

	class ScopedPagedInkEviction
	{
	public:
		explicit ScopedPagedInkEviction(PagedInkStore& store, bool requiresHealthyFile = true) noexcept
			: store_(store.TryBeginEviction(requiresHealthyFile) ? &store : nullptr) {}
		~ScopedPagedInkEviction() { if (store_) store_->EndEviction(); }
		ScopedPagedInkEviction(const ScopedPagedInkEviction&) = delete;
		ScopedPagedInkEviction& operator=(const ScopedPagedInkEviction&) = delete;
		explicit operator bool() const noexcept { return store_ != nullptr; }

	private:
		PagedInkStore* store_;
	};

	struct ActivePresentationSlotRefs
	{
		std::optional<InkCanvasCollection>& document;
		std::vector<CanvasPageRuntimeState>& pageRuntimeStates;
		RetainedPresentationSlides& retainedSlides;
		std::size_t& currentPageIndex;
		std::optional<Bridge::PresentationTarget>& target;
		std::vector<PresentationPageState>& pages;
		PagedInkStore*& store;
		bool& persistenceInitialized;
		bool& emptyLaneVerified;
		bool& loadPending;
		std::uint64_t& slotGeneration;
	};

	ActivePresentationSlotRefs DocumentSlotRefs(DrawingDocumentSlot& slot) noexcept
	{
		return { slot.document, slot.pageRuntimeStates, slot.retainedSlides,
			slot.currentPageIndex, slot.presentationTarget, slot.presentationPages, slot.presentationStore,
			slot.persistenceInitialized, slot.emptyLaneVerified, slot.loadPending, slot.slotGeneration };
	}

	bool PresentationPageNeedsLoad(ActivePresentationSlotRefs slot) noexcept
	{
		return slot.currentPageIndex < slot.pages.size() &&
			slot.pages[slot.currentPageIndex].residency != PresentationPageResidency::Resident;
	}

	PageUnloadResult PresentationUnloadDecision(const PresentationPageState& state,
		const CanvasPageRuntimeState& runtime, bool current, bool enabled, PagedInkFileState file) noexcept
	{
		return EvaluateUnload({current, enabled,
			state.residency == PresentationPageResidency::Loading || runtime.intervalLoadPending ||
				state.previousLoadBoundary.has_value(),
			state.degraded || state.unloadWriteFailed,
			!file.failed && !file.sealed && !file.tailUnconfirmed,
			state.pendingWrites, state.confirmedRevision == state.revision ? state.unloadConfirmedRevision : std::nullopt, state.revision});
	}

	PageUnloadResult EvictPresentationPage(ActivePresentationSlotRefs slot, InkPage& page,
		CanvasPageRuntimeState& runtime, PresentationPageState& state, bool current, PagedInkFileState file)
	{
		const auto decision = PresentationUnloadDecision(state, runtime, current,
			slot.store && slot.store->PersistenceEnabled(), file);
		if (decision != PageUnloadResult::Unload) return decision;
		// worker 在判定后仍可能开始写入或压缩，替换唯一热副本前再取得实时许可。
		const ScopedPagedInkEviction permit(*slot.store);
		if (!permit) return PageUnloadResult::KeepUnconfirmed;
		try
		{
			InkPage shell(page.PageGuid());
			const auto* canvas = page.FindCanvas(kDefaultDeviceKey);
			if (!shell.GetOrCreateCanvas(kDefaultDeviceKey, canvas ? canvas->Viewport() : InkViewport{}))
				return PageUnloadResult::KeepUnconfirmed;
			CanvasPageRuntimeState emptyRuntime;
			page = std::move(shell);
			runtime = std::move(emptyRuntime);
			state.residency = PresentationPageResidency::Cold;
			state.unloadRequested = false;
			return PageUnloadResult::Unload;
		}
		catch (const std::bad_alloc&)
		{
			slot.store->RequestEvictionRetry();
			return PageUnloadResult::KeepUnconfirmed;
		}
	}

	bool CanInstallPreviousClearInterval(const CanvasPageRuntimeState& runtime,
		std::uint32_t completedInterval) noexcept
	{
		if (!runtime.intervalLoadPending || runtime.intervalOrdinal == 0
			|| completedInterval + 1 != runtime.intervalOrdinal) return false;
		const auto visible = runtime.history.LastVisibleItem();
		return !visible || visible->index < runtime.undoFloor;
	}

	// worker 预先物化的冷页（C2a S3）：InkStroke、足迹、合成树与空间索引都已建好；
	// raster token 是绘制线程的单调计数，留到安装时按原顺序重新分配。
	struct PreparedCanvasPage
	{
		draw3::uink::UInkGuid pageGuid;
		std::optional<std::pair<InkPage, CanvasPageRuntimeState>> page;
		double footprintMs = 0.0;
	};

	// 接管 worker 载荷：每份载荷只能接管一次；身份不符或已被接管时返回空，调用方按原路径物化。
	template<class AllocateToken>
	auto AdoptPreparedCanvasPage(const std::shared_ptr<void>& prepared,
		const draw3::uink::Draw3UInkCanvasSnapshot& source, AllocateToken&& allocateRasterStateToken)
		-> std::optional<std::pair<InkPage, CanvasPageRuntimeState>>
	{
		auto* payload = static_cast<PreparedCanvasPage*>(prepared.get());
		if (!payload || !payload->page || payload->pageGuid.Bytes() != source.pageGuid.Bytes())
			return std::nullopt;
		std::optional<std::pair<InkPage, CanvasPageRuntimeState>> result = std::move(payload->page);
		payload->page.reset();
		// 与 MaterializeCanvasPage 相同的分配顺序：先页状态，再逐项 after。
		auto& runtime = result->second;
		runtime.rasterState = allocateRasterStateToken();
		for (size_t index = 0; index < runtime.beforeStates.size(); ++index)
		{
			runtime.beforeStates[index] = runtime.rasterState;
			runtime.afterStates[index] = allocateRasterStateToken();
			runtime.rasterState = runtime.afterStates[index];
		}
		return result;
	}

	bool BeginPresentationPageRead(ActivePresentationSlotRefs slot) noexcept
	{
		if (!slot.store || !slot.target || !slot.document || !PresentationPageNeedsLoad(slot)) return false;
		auto& page = slot.pages[slot.currentPageIndex];
		if (page.residency == PresentationPageResidency::Loading || !page.confirmedRevision ||
			page.confirmedRevision != page.revision) return false;
		const auto guid = slot.document->PageAt(slot.currentPageIndex)->PageGuid();
		page.StartRead(*slot.target);
		if (slot.store->Load({draw3::uink::UInkGuid(guid.Bytes()), slot.slotGeneration,
			page.pageLoadGeneration}) != PagedInkAdmission::Accepted)
		{
			page.residency = PresentationPageResidency::Failed;
			return false;
		}
		return true;
	}

	enum class PresentationReadSettlement { Stale, Installed, Failed };

	// 跳过内容的导入仍能显示，但不能作为整页重写的唯一来源。
	bool PresentationReadLostContent(const PagedInkPageResult& read) noexcept
	{
		const auto& counts = read.fallbackCounts;
		return read.degraded || read.readDegraded || counts.invalidInkSkipped || counts.invalidShapeSkipped ||
			counts.geometryLimit || counts.footprintBudget || counts.upperLayerEraseSkipped || counts.mediaSkipped ||
			counts.multipleClears;
	}

	template<class AllocateToken>
	bool InstallPresentationPageRead(InkPage& page, CanvasPageRuntimeState& runtime, PresentationPageState& state,
		const PagedInkCompletion& completion, AllocateToken&& allocateToken)
	{
		if (!state.metadata || state.confirmedRevision != state.revision ||
			completion.result != PagedInkResult::Succeeded || completion.confirmedRevision != state.confirmedRevision ||
			completion.confirmedBoundary != state.confirmedBoundary || !completion.snapshot ||
			completion.snapshot->pageGuid.Bytes() != page.PageGuid().Bytes() ||
			completion.snapshot->binding.value_or(0) != state.metadata->binding ||
			completion.snapshot->pageIndex != state.metadata->pageIndex ||
			completion.snapshot->pageNumber != state.metadata->pageNumber ||
			completion.snapshot->slideId != state.metadata->slideId ||
			completion.snapshot->retained != (state.metadata->pageState == 1) ||
			completion.snapshot->endScreen != (state.metadata->pageKind == 1) ||
			completion.snapshot->intervalOrdinal != (state.confirmedBoundary ? 1u : 0u))
			return false;
		auto loaded = AdoptPreparedCanvasPage(completion.prepared, *completion.snapshot, allocateToken);
		if (!loaded) loaded = MaterializeCanvasPage(*completion.snapshot, false, allocateToken);
		if (!loaded) return false;
		loaded->second.previousClearUndoAvailable = state.previousIntervalOnDisk.has_value();
		page = std::move(loaded->first);
		runtime = std::move(loaded->second);
		state.degraded |= PresentationReadLostContent(completion);
		state.residency = PresentationPageResidency::Resident;
		state.unloadRequested = false;
		state.unloadConfirmedRevision.reset();
		return true;
	}

	template<class AllocateToken>
	PresentationReadSettlement CompletePresentationPageRead(ActivePresentationSlotRefs slot,
		const PagedInkCompletion& completion, AllocateToken&& allocateToken)
	{
		const auto& id = completion.identity;
		if (!slot.document || !slot.target || slot.currentPageIndex >= slot.pages.size() ||
			id.kind != PagedInkRequestKind::Load || id.slotGeneration != slot.slotGeneration)
			return PresentationReadSettlement::Stale;
		auto& state = slot.pages[slot.currentPageIndex];
		auto* shell = slot.document->PageAt(slot.currentPageIndex);
		if (!shell || !state.MatchesRead(*slot.target, slot.slotGeneration, shell->PageGuid(), id))
			return PresentationReadSettlement::Stale;
		slot.loadPending = false;
		state.residency = PresentationPageResidency::Failed;
		try
		{
			return InstallPresentationPageRead(*shell, slot.pageRuntimeStates[slot.currentPageIndex],
				state, completion, allocateToken) ? PresentationReadSettlement::Installed : PresentationReadSettlement::Failed;
		}
		catch (const std::bad_alloc&) { return PresentationReadSettlement::Failed; }
	}

	// 白板视角的会话内侧表：不写 UInk、不改 revision；被驱逐的冷页重载后按页恢复。
	class WhiteboardViewportMemory
	{
	public:
		void Remember(size_t page, const InkViewport& viewport)
		{
			if (viewports_.size() <= page) viewports_.resize(page + 1);
			viewports_[page] = viewport;
		}
		InkViewport Recall(size_t page) const noexcept
		{
			return page < viewports_.size() ? viewports_[page].value_or(InkViewport{}) : InkViewport{};
		}
		// 把记忆视角写回该页 canvas；SetViewport 拒绝（非有限等）时回退 (0,0)。
		void Restore(size_t page, InkCanvas& canvas, InkViewport fallback = {}) const noexcept
		{
			auto viewport = page < viewports_.size() ? viewports_[page].value_or(fallback) : fallback;
			viewport.x = RoundCanvasViewportCoordinate(viewport.x);
			viewport.y = RoundCanvasViewportCoordinate(viewport.y);
			if (!canvas.SetViewport(viewport)) (void)canvas.SetViewport(InkViewport{});
		}

	private:
		std::vector<std::optional<InkViewport>> viewports_;
	};

	struct WhiteboardPreviousLoad
	{
		std::size_t page;
		uint64_t revision, loadGeneration, shortcutId;
		std::optional<PagedInkBoundaryIdentity> boundary;
	};

	struct DesktopJournalState
	{
		std::uint64_t revision = 0;
		std::optional<std::uint64_t> confirmedRevision;
		std::uint32_t pendingWrites = 0;
		bool saveRequested = false;
		std::uint64_t epoch = 1;
		// Clear 后的换文件：未准入或失败时 rotatePending（下次写入前或空闲时重试），已准入未回执时 rotateInFlight。
		// 两者任一成立时不写新区间：成功回执之前新区间可能接到清前文件后面，或被迟到的重试清掉登记。
		bool rotatePending = false;
		bool rotateInFlight = false;
		std::uint32_t rotateIdleRetries = 0; // 每个 epoch 空闲重试上限 3 次
		bool confirmedDegraded = false; // 确认的版本冷读会跳过内容：不能用来交接恢复的墨迹
		// 只有离开桌面所要求的 Full 回执能授权释放。Append 确认仍只供崩溃恢复。
		std::optional<std::uint64_t> unloadRevision, fullQueuedRevision;
		bool unloadRequested = false, unloadFailed = false, cold = false;
		bool coldHasInk = false;
		bool devicesIncomplete = false; // 多屏 8：读回或恢复的副屏设备画布没能完整装回：不做整页写入
		draw3::uink::UInkGuid unloadGuid;
		PageUnloadResult unloadResult = PageUnloadResult::KeepCurrent;
		std::uint64_t loadGeneration = 0;
		draw3::uink::UInkGuid rotateGuid; // Rotate 的队列身份（被清的桌面页）；切到白板/PPT 后仍可重试
	};

	struct DesktopRecoveryDurable { std::uint64_t epoch = 0; std::uint64_t revision = 0; };

	struct DrawingEnvironments
	{
		struct Desktop
		{
			DrawingDocumentSlot slot;
			DesktopJournalState journal;
			std::optional<PagedInkStore> store;
			std::uint64_t clearGeneration = 0;
			std::optional<DesktopClearRecovery> clearRecovery;
			std::wstring clearArchivePath;
			std::optional<DesktopRecoveryDurable> recoveryDurable;
			// 多屏 8：不在场显示器的设备页，不渲染；保存留档时作为额外设备画布写入，拓扑变化时参与合并，Clear 时清掉。
			std::vector<DesktopInkHiddenDisplay> hiddenDisplays;
		} desktop;
		struct Whiteboard
		{
			DrawingDocumentSlot slot;
			std::vector<WhiteboardTheme> themes;
			std::vector<WhiteboardPageState> pages;
			WhiteboardViewportMemory viewports;
			std::optional<std::size_t> loading;
			std::uint64_t loadingGeneration = 0, nextLoadGeneration = 0;
			CanvasCommandType loadingCommand = CanvasCommandType::NextPage;
			std::optional<CanvasCommand> pageReady;
			std::optional<WhiteboardPreviousLoad> previousLoad;
			std::optional<PagedInkCompletion> previousReady;
			bool readFailed = false;
			std::optional<PagedInkStore> store;
			std::uint64_t generation = 1;
			bool recoveryDurablePending = false;
		} whiteboard;
		struct Presentation
		{
			DrawingDocumentSlot isolatedSlot;
			PresentationParkedSlots slots;
			bool evictionWake = false;
			std::uint64_t nextSlotGeneration = 1;
			std::optional<Bridge::PresentationKey> activeKey;
			std::optional<Bridge::PresentationTarget> activeTarget;
			RetainedPresentationSlides activeRetainedSlides;
			std::vector<PresentationPageState> activePages;
			PagedInkStore* activeStore = nullptr;
			bool persistenceInitialized = false, emptyLaneVerified = false, loadPending = false;
			std::uint64_t slotGeneration = 0;
		} presentation;

		Bridge::Workspace activeWorkspace = Bridge::Workspace::Desktop;
		std::optional<InkCanvasCollection> document;
		std::size_t currentPageIndex = 0;
		std::vector<CanvasPageRuntimeState> pageRuntimeStates;
		// 多屏 4：当前处理的设备（每屏目标的画布）；单屏与开关关闭时恒为默认设备键。
		DeviceKey activeDevice = kDefaultDeviceKey;
		DeviceKey ActiveDevice() const noexcept { return activeDevice; }

		InkPage* ActivePage() noexcept
		{
			return document ? document->PageAt(currentPageIndex) : nullptr;
		}

		InkCanvas* ActiveCanvas() noexcept
		{
			auto* page = ActivePage();
			return page ? page->FindCanvas(activeDevice) : nullptr;
		}

		// 把当前环境全部已加载页的运行态与当前页画布切到设备 device；现有按“当前运行态/当前画布”编写的路径随之作用于该屏。
		void SetActiveDevice(DeviceKey device)
		{
			// 强保证：建画布或切换中途抛出时，已切换的页退回原设备，调用方看到的状态不变。
			const DeviceKey previous = activeDevice;
			size_t switched = 0;
			try
			{
				if (auto* page = ActivePage(); page && !page->FindCanvas(device))
				{
					const auto* base = page->FindCanvas(kDefaultDeviceKey);
					(void)page->GetOrCreateCanvas(device, base ? base->Viewport() : InkViewport{});
				}
				for (; switched < pageRuntimeStates.size(); ++switched)
					(void)SwitchPageDevice(pageRuntimeStates[switched], device);
			}
			catch (...)
			{
				for (size_t index = 0; index < switched; ++index)
					(void)SwitchPageDevice(pageRuntimeStates[index], previous); // 目标暂存已存在：原位交换
				throw;
			}
			activeDevice = device;
		}

		// 按 Run 原局部量的逆序释放。worker 关闭时，它们的唤醒上下文仍然存活。
		void ResetSlots() noexcept
		{
			whiteboard.recoveryDurablePending = false;
			desktop.recoveryDurable.reset();
			presentation.slotGeneration = 0;
			presentation.loadPending = false;
			presentation.emptyLaneVerified = false;
			presentation.persistenceInitialized = false;
			presentation.activeStore = nullptr;
			decltype(presentation.activePages){}.swap(presentation.activePages);
			RetainedPresentationSlides{}.swap(presentation.activeRetainedSlides);
			presentation.activeTarget.reset();
			presentation.activeKey.reset();
			presentation.nextSlotGeneration = 1;
			presentation.evictionWake = false;
			presentation.slots.clear();
			desktop.clearRecovery.reset();
			presentation.isolatedSlot = {};
			whiteboard.generation = 1;
			desktop.store.reset();
			desktop.journal = {};
			whiteboard.store.reset();
			whiteboard.readFailed = false;
			whiteboard.previousReady.reset();
			whiteboard.previousLoad.reset();
			whiteboard.pageReady.reset();
			whiteboard.loadingCommand = CanvasCommandType::NextPage;
			whiteboard.nextLoadGeneration = 0;
			whiteboard.loadingGeneration = 0;
			whiteboard.loading.reset();
			whiteboard.viewports = {};
			decltype(whiteboard.pages){}.swap(whiteboard.pages);
			decltype(whiteboard.themes){}.swap(whiteboard.themes);
			whiteboard.slot = {};
			desktop.slot = {};
			decltype(pageRuntimeStates){}.swap(pageRuntimeStates);
			std::wstring{}.swap(desktop.clearArchivePath);
		}

		void Reset() noexcept
		{
			ResetSlots();
			document.reset();
			currentPageIndex = 0;
			desktop.clearGeneration = 0;
			activeWorkspace = Bridge::Workspace::Desktop;
		}
	};

	struct CanvasContentRef
	{
		CanvasContentIdentity identity;
		InkCanvasCollection* document = nullptr;
		InkPage* page = nullptr;
		InkCanvas* canvas = nullptr;
		WhiteboardBackground background;
	};

	struct CanvasView
	{
		CanvasContentRef content;
		InkViewport viewport;
		RECT clipInTarget{};
		float opacity = 1.0f;
		std::uint32_t zOrder = 0;
		std::uint64_t revision = 0;
	};

	struct ViewTransform
	{
		POINT clientOriginOnScreen{};
		POINT viewportOffset{};
		float dpiScale = 1.0f;
		std::uint64_t revision = 0;

		POINT ContentOriginOnScreen() const noexcept
		{
			return { clientOriginOnScreen.x - viewportOffset.x, clientOriginOnScreen.y - viewportOffset.y };
		}
	};

	using Targets::EnvironmentTarget;
	using Targets::TargetPresentationKind;
	using Targets::SameEnvironmentTarget;

	// 逐字段比较：模块接口里对该聚合使用 = default 的比较运算符时，导入方会触发 MSVC 内部错误（C1001）。
	// 逐字段比较：CanvasContentIdentity 的隐藏友元 == 定义在全局模块片段包含的头文件里，
	// 在模块接口的内联函数中使用它，导入方会触发 MSVC 内部错误（C1001，symbols.c）。
	inline bool SameCanvasContent(const CanvasContentIdentity& left, const CanvasContentIdentity& right) noexcept
	{
		return left.workspace == right.workspace && left.workspaceGuid == right.workspaceGuid
			&& left.pageGuid == right.pageGuid && left.deviceKey == right.deviceKey
			&& left.pageIndex == right.pageIndex && left.canvasAvailable == right.canvasAvailable;
	}

	struct RoutedContactId
	{
		uint32_t contextId = 0, contactId = 0;
		uint64_t generation = 0;
	};

	struct RoutedContactEvent
	{
		RoutedContactId id;
		InputDeviceType source{};
		ContactPhase phase{};
		PointF client{}, world{};
		uint64_t revision = 0, claim = 0, ticket = 0;
		int64_t qpc = 0;
		// 白板控件按钮凭据：路由 Down 时按 tablet cursorId 唯一对照生成，同接触各阶段共用；无凭据为空。
		Haptics::Click click;
	};

	class IInputHitProvider
	{
	public:
		virtual ~IInputHitProvider() = default;
		virtual std::optional<uint64_t> HitTest(PointF client, InputDeviceType source, uint64_t committedRevision) const = 0;
		// 邮箱在此一次保留 Down 和终态两个位置；同线程消费者无需预留。
		virtual bool TryReserve(const RoutedContactEvent&) { return true; }
		virtual bool PreserveTrajectory(const RoutedContactEvent&) const { return false; }
		virtual std::function<bool(POINT)> NavigationHitTest(uint64_t) const { return {}; }
		// 旧控件已撤下、替代帧尚未受理时，只拦截原范围，不交付输入。
		virtual bool RejectWithdrawn(PointF) const { return false; }
		// 命中所依赖的内部状态摘要（触觉悬停层去重，E2b）：可见、撤下、已受理代际等任一变化时须改变。
		virtual uint64_t HitStateKey() const { return 0; }
		virtual void Hover(std::optional<PointF>, uint64_t) {}
		virtual void Deliver(const RoutedContactEvent& event) = 0;
		virtual void Cancel(const RoutedContactId& id) = 0;
		// 窗口级批量取消（取消代际、整体取消认领、提供者注销、窗口消息导致的源取消）：提供者的下游只撤销未激活的触觉凭据（E3）。
		virtual void CancelWindowCleanup(const RoutedContactId& id) { Cancel(id); }
		virtual bool AwaitCancellations(std::chrono::milliseconds) { return true; }
		virtual void ReclaimCancelled() {}
	};

	struct PresentationTarget;
	enum class ContactRoute { Canvas, Claimed, Rejected };
	enum class ReadOnlyLayerHit { Canvas, Control, Withdrawn };

	class TargetInputRouter
	{
	public:
		void Register(Layers::LayerKind layer, IInputHitProvider& provider)
		{
			auto& list = providers_[static_cast<size_t>(layer)];
			if (std::find(list.begin(), list.end(), &provider) == list.end()) list.push_back(&provider);
		}
		// 仅在绘制线程调用。先停止新认领，再给旧票据终态；确认期间不持协调器或窗口锁。
		bool Unregister(IInputHitProvider& provider, ContactInputCoordinator& input, const char* logPrefix = nullptr)
		{
			for (auto& list : providers_) std::erase(list, &provider);
			if (hover_ == &provider) { provider.Hover(std::nullopt, 0); hover_ = nullptr; }
			CancelClaimed(input, &provider);
			if (provider.AwaitCancellations(std::chrono::milliseconds(250))) return true;
			if (logPrefix)
				DiagnosticOutput::Printf(DiagnosticOutput::OutWarn,
					"[Draw3Input] %s routed cancellation acknowledgement timed out\n", logPrefix);
			else
				DiagnosticOutput::Text(DiagnosticOutput::OutWarn, "[Draw3Input] routed cancellation acknowledgement timed out\n");
			provider.ReclaimCancelled();
			return false;
		}
		std::function<bool(POINT)> NavigationHitTest(const PresentationTarget& target) const;
		void Hover(const PresentationTarget& target, std::optional<PointF> client);
		// 只读层命中（触觉悬停层，E2b）：与 Hover / RouteDown 同一扫描，不写 hover_、不调 provider->Hover、不预约。仅绘制线程调用。
		ReadOnlyLayerHit HitLayerReadOnly(const PresentationTarget& target, PointF client, InputDeviceType source) const;
		// 全部提供者的命中状态摘要（含注册顺序）；与已提交代际一起作为只读命中的去重键。
		uint64_t HitStateKey() const noexcept
		{
			uint64_t key = 1469598103934665603ull;
			const auto mix = [&key](uint64_t value) noexcept { key = (key ^ value) * 1099511628211ull; };
			for (const auto& list : providers_)
			{
				mix(list.size());
				for (const auto* provider : list) { mix(reinterpret_cast<uintptr_t>(provider)); mix(provider->HitStateKey()); }
			}
			return key;
		}
		// 光标只读已交付的位置。终态或注销后 owner 移除，绝不读取已回收的 contact slot。
		std::optional<PointF> ClaimedTouchPosition(uint64_t generation) const noexcept
		{
			for (const auto& owner : active_)
				if (owner.event.source == InputDeviceType::Touch && owner.event.id.generation == generation)
					return owner.event.client;
			return {};
		}
		uint64_t TouchRevision() const noexcept { return touchRevision_; }
		size_t ActiveClaimedCount() const noexcept { return active_.size(); }
		std::optional<ContactRoute> LastRoute() const noexcept { return lastRoute_; }
		std::optional<Layers::LayerKind> LastProviderLayer() const noexcept { return lastProviderLayer_; }
		ContactRoute RouteDown(const PresentationTarget& target, ContactInputCoordinator& input, ContactHandle handle, bool observe = false,
			WhiteboardControlsTestProbe* probe = nullptr, Haptics::Click click = {});
		void Drain(ContactInputCoordinator& input, uint64_t beforeOrdinal = UINT64_MAX)
		{
			if (active_.empty()) return;
			trajectory_.clear();
			for (auto it = active_.begin(); it != active_.end();)
			{
				if (input.RoutedCancelPrecedesTerminal(it->handle))
				{
					Cancel(*it, "cancel-epoch", true);
					input.DiscardUntilTerminal(it->handle);
				}
				else if (it->trajectoryOrdinal)
				{
					if (input.ReadRoutedTrajectory(it->handle, it->trajectoryOrdinal, trajectory_, beforeOrdinal)) { ++it; continue; }
					Cancel(*it, "trajectory-gap", false); // 环已覆盖或采样缺口，沿用形状拖动失效时的取消语义。
					input.DiscardUntilTerminal(it->handle);
				}
				else if (!Advance(*it, input)) { ++it; continue; }
				if (it->event.source == InputDeviceType::Touch) ++touchRevision_;
				it = active_.erase(it);
			}
			// 多指变换必须按输入顺序交错交付，不能把各手指分别批量更新到末点。
			if (trajectory_.empty()) return;
			std::sort(trajectory_.begin(), trajectory_.end(), [](const auto& a, const auto& b) { return a.ordinal < b.ordinal; });
			for (const auto& event : trajectory_)
			{
				auto it = std::find_if(active_.begin(), active_.end(), [&](const auto& owner)
					{ return owner.handle.record == event.handle.record && owner.handle.generation == event.handle.generation; });
				if (it == active_.end()) continue;
				if (event.snapshot.phase == ContactPhase::Move) { Deliver(*it, event.snapshot); continue; }
				if (event.snapshot.phase == ContactPhase::Cancelled || input.RoutedCancelPrecedesTerminal(it->handle))
				{
					const bool source = event.snapshot.phase == ContactPhase::Cancelled;
					Cancel(*it, source ? "source-cancel" : "cancel-epoch", !source || event.snapshot.windowCancel);
				}
				else Deliver(*it, event.snapshot);
				input.Recycle(it->handle);
				if (it->event.source == InputDeviceType::Touch) ++touchRevision_;
				active_.erase(it);
			}
		}
		void CancelClaimed(ContactInputCoordinator& input, IInputHitProvider* only = nullptr)
		{
			for (auto it = active_.begin(); it != active_.end();)
			{
				if (only && it->provider != only) { ++it; continue; }
				Cancel(*it, only ? "provider-unregistered" : "cancel-all-claimed", true);
				input.DiscardUntilTerminal(it->handle);
				if (it->event.source == InputDeviceType::Touch) ++touchRevision_;
				it = active_.erase(it);
			}
		}

	private:
		// 自顶层扫描：首个撤下拦截或首个命中即停止；无副作用。
		struct LayerScanHit
		{
			IInputHitProvider* provider = nullptr;
			size_t layer = 0;
			uint64_t revision = 0, ticket = 0;
			bool withdrawn = false;
		};
		std::optional<LayerScanHit> ScanLayers(const PresentationTarget& target, PointF client, InputDeviceType source) const;
		struct Owner
		{
			IInputHitProvider* provider;
			ContactHandle handle;
			RoutedContactEvent event;
			PointF worldOffset;
			uint64_t sequence, trajectoryOrdinal;
			WhiteboardControlsTestProbe* probe;
		};
		static void NoteTerminal(const Owner& owner, const char* terminal)
		{
			if (owner.probe)
			{
				const auto& id = owner.event.id;
				owner.probe->ObserveContact(id.contextId, id.contactId, id.generation, "ended", nullptr, terminal);
			}
		}
		// windowCleanup：窗口级取消（取消代际、整体取消认领、提供者注销、窗口消息导致的源取消）只撤销未激活凭据，
		// 已激活意味着动作已执行；接触级取消（真实源取消、轨迹缺口）使本接触凭据原子失效（E3，design §10.6）。
		static void Cancel(Owner& owner, const char* reason, bool windowCleanup)
		{
			if (owner.event.click) { if (windowCleanup) owner.event.click->RevokePending(); else owner.event.click->RevokeHard(); }
			if (windowCleanup) owner.provider->CancelWindowCleanup(owner.event.id);
			else owner.provider->Cancel(owner.event.id);
			NoteTerminal(owner, reason);
		}
		void Deliver(Owner& owner, const ContactSnapshot& sample)
		{
			if (owner.event.source == InputDeviceType::Touch && (owner.event.client.x != sample.position.x ||
				owner.event.client.y != sample.position.y)) ++touchRevision_;
			if (sample.phase == ContactPhase::Up && owner.event.click)
				owner.event.click->upAt.store(GetTickCount64(), std::memory_order_release);
			owner.event.phase = sample.phase;
			owner.event.client = sample.position;
			owner.event.world = { sample.position.x + owner.worldOffset.x, sample.position.y + owner.worldOffset.y };
			owner.event.qpc = sample.qpc;
			owner.provider->Deliver(owner.event);
			if (sample.phase == ContactPhase::Up) NoteTerminal(owner, "up");
			owner.sequence = sample.sequence;
		}
		bool Advance(Owner& owner, ContactInputCoordinator& input)
		{
			ContactSnapshot latest;
			if (!input.TryReadSnapshot(owner.handle, latest) || latest.sequence == owner.sequence) return false;
			if (latest.phase == ContactPhase::Move) { Deliver(owner, latest); return false; }
			if (latest.phase != ContactPhase::Up && latest.phase != ContactPhase::Cancelled) return false;
			if (input.RoutedCancelPrecedesTerminal(owner.handle))
			{
				Cancel(owner, "cancel-epoch", true);
				input.Recycle(owner.handle);
				return true;
			}
			ContactSnapshot move;
			if (input.ReadMoveBeforeTerminal(owner.handle, move) && move.sequence != owner.sequence) Deliver(owner, move);
			if (latest.phase == ContactPhase::Cancelled) Cancel(owner, "source-cancel", latest.windowCancel);
			else Deliver(owner, latest);
			input.Recycle(owner.handle);
			return true;
		}

		std::array<std::vector<IInputHitProvider*>, Layers::order.size()> providers_;
		std::vector<Owner> active_;
		IInputHitProvider* hover_ = nullptr;
		uint64_t touchRevision_ = 0;
		std::optional<ContactRoute> lastRoute_;
		std::optional<Layers::LayerKind> lastProviderLayer_;
		std::vector<ContactNavigationEvent> trajectory_;
	};

	struct PresentationTarget
	{
		EnvironmentTarget window;
		std::vector<CanvasView> canvasViews{1};
		ViewTransform transform;
		Layers::LayerTable upperLayers;
		TargetInputRouter inputRouter;
	};

	inline void UpdateCanvasViewBinding(PresentationTarget& target, DrawingEnvironments& environments,
		EnvironmentTarget window, POINT origin, LONG width, LONG height, float dpiScale) noexcept
	{
		auto& view = target.canvasViews.front();
		auto* page = environments.ActivePage();
		// 多屏 5：视图绑定当前处理目标的设备画布（附属目标作用域内为该屏的设备画布）。
		auto* canvas = page ? page->FindCanvas(environments.activeDevice) : nullptr;
		CanvasContentIdentity identity;
		identity.workspace = environments.activeWorkspace;
		identity.pageIndex = environments.currentPageIndex;
		if (page)
		{
			identity.workspaceGuid = environments.document->WorkspaceGuid().Bytes();
			identity.pageGuid = page->PageGuid().Bytes();
			identity.deviceKey = environments.activeDevice.Value(); // 与查找画布用同一设备键
			identity.canvasAvailable = canvas != nullptr;
		}
		const auto viewport = canvas ? canvas->Viewport() : InkViewport{};
		const auto& old = target.transform;
		if (view.revision == 0 || !SameCanvasContent(identity, view.content.identity) || !SameEnvironmentTarget(window, target.window) ||
			viewport.x != view.viewport.x || viewport.y != view.viewport.y || viewport.scale != view.viewport.scale ||
			width != view.clipInTarget.right || height != view.clipInTarget.bottom || dpiScale != old.dpiScale ||
			origin.x != old.clientOriginOnScreen.x || origin.y != old.clientOriginOnScreen.y)
			++view.revision;

		// 同一页在恢复时也可能替换存储；即使身份与视口相同，借用指针仍须刷新。
		view.content = { identity, environments.document ? &*environments.document : nullptr, page, canvas };
		if (identity.workspace == Bridge::Workspace::Whiteboard && window.kind == TargetPresentationKind::OpaqueWindow)
		{
			const auto& themes = environments.whiteboard.themes;
			view.content.background.SetTheme(identity.pageIndex < themes.size() ? themes[identity.pageIndex] : WhiteboardTheme{});
		}
		view.viewport = viewport;
		view.clipInTarget = { 0, 0, width, height };
		target.window = window;
		target.transform = { origin, { static_cast<LONG>(std::lround(viewport.x)),
			static_cast<LONG>(std::lround(viewport.y)) }, dpiScale, view.revision };
	}

	inline const CanvasView& HitCanvasView(const PresentationTarget& target, draw3::shapes::Vec2) noexcept
	{
		return target.canvasViews.front();
	}

	// 已开始的接触使用 Down 锁存的视口；抬笔与致命退出封口均走同一换算。
	inline draw3::shapes::Vec2 TargetPointToContent(const InkViewport& viewport, draw3::shapes::Vec2 point) noexcept
	{
		return { point.x + viewport.x, point.y + viewport.y };
	}

	inline draw3::shapes::Vec2 TargetPointToContent(const PresentationTarget&, const CanvasView& view,
		draw3::shapes::Vec2 point) noexcept
	{
		// 输入已是客户区设备像素，DPI 只影响工具尺寸。Down 锁存此偏移，直至该笔结束。
		return TargetPointToContent(view.viewport, point);
	}

	inline std::function<bool(POINT)> TargetInputRouter::NavigationHitTest(const PresentationTarget& target) const
	{
		std::vector<std::function<bool(POINT)>> hits;
		for (size_t layer = providers_.size(); layer-- > 0;)
		{
			const auto& committed = target.upperLayers.Committed(static_cast<Layers::LayerKind>(layer));
			const auto revision = std::any_of(committed.tiles.begin(), committed.tiles.end(),
				[](const auto& tile) { return tile.visible; }) ? committed.revision : 0;
			for (auto it = providers_[layer].rbegin(); it != providers_[layer].rend(); ++it)
				if (auto hit = (*it)->NavigationHitTest(revision)) hits.push_back(std::move(hit));
		}
		if (hits.empty()) return {};
		// 捕获的是各提供者的不可变上屏副本，窗口线程永远不借用提供者对象。
		return [hits = std::move(hits)](POINT point)
		{
			return std::any_of(hits.begin(), hits.end(), [&](const auto& hit) { return hit(point); });
		};
	}

	inline std::optional<TargetInputRouter::LayerScanHit> TargetInputRouter::ScanLayers(const PresentationTarget& target, PointF client,
		InputDeviceType source) const
	{
		for (size_t layer = providers_.size(); layer-- > 0;)
		{
			const auto& committed = target.upperLayers.Committed(static_cast<Layers::LayerKind>(layer));
			if (providers_[layer].empty()) continue;
			const bool visible = committed.revision && std::any_of(committed.tiles.begin(), committed.tiles.end(),
				[](const auto& tile) { return tile.visible; });
			for (auto it = providers_[layer].rbegin(); it != providers_[layer].rend(); ++it)
			{
				if ((*it)->RejectWithdrawn(client)) return LayerScanHit{*it, layer, committed.revision, 0, true};
				if (!visible) continue;
				if (const auto hit = (*it)->HitTest(client, source, committed.revision))
					return LayerScanHit{*it, layer, committed.revision, *hit, false};
			}
		}
		return {};
	}

	inline ReadOnlyLayerHit TargetInputRouter::HitLayerReadOnly(const PresentationTarget& target, PointF client, InputDeviceType source) const
	{
		const auto hit = ScanLayers(target, client, source);
		return !hit ? ReadOnlyLayerHit::Canvas : hit->withdrawn ? ReadOnlyLayerHit::Withdrawn : ReadOnlyLayerHit::Control;
	}

	inline void TargetInputRouter::Hover(const PresentationTarget& target, std::optional<PointF> client)
	{
		IInputHitProvider* next = nullptr;
		uint64_t claim = 0;
		// 撤下拦截时不悬停任何提供者。
		if (client)
			if (const auto hit = ScanLayers(target, *client, InputDeviceType::MouseLeft); hit && !hit->withdrawn)
			{
				next = hit->provider;
				claim = hit->ticket;
			}
		if (hover_ && hover_ != next) hover_->Hover(std::nullopt, 0);
		hover_ = next;
		if (hover_) hover_->Hover(client, claim);
	}

	inline ContactRoute TargetInputRouter::RouteDown(const PresentationTarget& target, ContactInputCoordinator& input, ContactHandle handle, bool observe,
		WhiteboardControlsTestProbe* probe, Haptics::Click click)
	{
		const auto result = [&](ContactRoute route, std::optional<Layers::LayerKind> provider) {
			if (observe) { lastRoute_ = route; lastProviderLayer_ = provider; }
			return route;
		};
		// Discard 或终态交付后槽位可立即复用，探针始终按原始身份归因。
		const RoutedContactId id{handle.record->TabletContextId(), handle.record->ContactId(), handle.generation};
		const auto note = [&](const char* decision, const char* owner = nullptr) {
			if (probe) probe->ObserveContact(id.contextId, id.contactId, id.generation, decision, owner);
		};
		const auto& down = handle.record->DownSnapshot();
		const auto source = handle.record->DeviceType();
		if (const auto hit = ScanLayers(target, down.position, source))
		{
			auto& provider = *hit->provider;
			const auto layer = hit->layer;
			if (hit->withdrawn)
			{
				note("hits-withdrawn");
				input.DiscardUntilTerminal(handle);
				return result(ContactRoute::Rejected, static_cast<Layers::LayerKind>(layer));
			}
			const auto ticket = hit->ticket;
			const auto& view = HitCanvasView(target, {down.position.x, down.position.y});
			const auto offset = TargetPointToContent(target, view, {});
			RoutedContactEvent event{id,
				source, ContactPhase::Down, down.position, {down.position.x + offset.x, down.position.y + offset.y},
				hit->revision, ticket, handle.generation, down.qpc};
			// 凭据只交给认领本接触的提供者；画布、拒收路径随本函数退出释放。
			event.click = std::move(click);
			// 旧窗口、失焦前排队的 Down 即使命中也不得穿透到墨迹。
			if (input.RoutedCancelPrecedesTerminal(handle))
			{
				note("cancel-before-reserve");
				input.DiscardUntilTerminal(handle);
				return result(ContactRoute::Rejected, static_cast<Layers::LayerKind>(layer));
			}
			active_.reserve(active_.size() + 1); // 在邮箱预约前完成可能失败的存储分配。
			if (!provider.TryReserve(event))
			{
				note("reservation-rejected");
				input.DiscardUntilTerminal(handle);
				return result(ContactRoute::Rejected, static_cast<Layers::LayerKind>(layer));
			}
			const bool preserve = source != InputDeviceType::MouseRight && provider.PreserveTrajectory(event);
			input.MarkRouted(handle, preserve);
			auto& owner = active_.emplace_back(Owner{&provider, handle, event, {offset.x, offset.y}, down.sequence,
				preserve ? handle.record->NavigationSequence() : 0, probe});
			if (probe)
			{
				const bool controls = layer == static_cast<size_t>(Layers::LayerKind::Controls);
				note("claimed", controls ? (ticket == 1 ? "main-bar" : ticket == 2 ? "left-pager" : "right-pager") : "shape-editor");
			}
			if (source == InputDeviceType::Touch) ++touchRevision_;
			provider.Deliver(event);
			if (preserve) Drain(input);
			else if (Advance(owner, input)) active_.pop_back();
			return result(ContactRoute::Claimed, static_cast<Layers::LayerKind>(layer));
		}
		note("canvas-hit", "canvas");
		return result(ContactRoute::Canvas, std::nullopt);
	}
}
