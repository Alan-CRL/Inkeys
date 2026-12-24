// 仅离屏自检在当前线程安装此脚本；通过真实命令队列同步观察命令帧的 L2。
struct PanHistoryCommandTest
{
	InkRenderer& reference;
	std::function<std::vector<uint32_t>(InkRenderer&)> pixels;
	Bridge::PresentationTarget slides;
	PagedInkStore& pptStore;
	bool finished = false;
	std::optional<HistoryOperationClass> lastHistoryClass{};
	bool failUndoAfterHot = false;
	bool lastHistoryRearmed = false;
	MovingRedoTestFailure redoTestFailure = MovingRedoTestFailure::None;
	size_t firstFrameResidentHits = 0;

	void Exercise(InkRenderer& renderer, WindowController& window, ContactInputCoordinator& input,
		CanvasPanInput& pan, std::optional<InkCanvasCollection>& document, size_t& pageIndex, std::vector<CanvasPageRuntimeState>& pages,
		InkHistoryGpuCache& gpu, TileReadiness& readiness, const std::function<InkHistoryRasterKey()>& key,
		const std::function<bool(std::span<const SignedTileCoordinate>, size_t, RECT&)>& ensure,
		ShapeUiRuntime& shapes,
		std::vector<BakedLaserStroke>& lasers, LaserTrailLifecycle& laserLife, const Bridge::Workspace& workspace,
		const std::function<InkRasterStateToken()>& allocate, const std::function<void(DirtyRegion&)>& consume,
		const std::function<RuntimeStroke*(ContactRecord*)>& drawingDown, const std::function<void(RuntimeStroke&)>& drawingSample,
		std::vector<RuntimeStroke*>& active, int64_t qpcFrequency,
		const std::function<void(int64_t, const std::function<bool(const InkViewport&)>&)>& navigate,
		uint64_t& rasterGeneration, const std::function<bool()>& serviceAtRest,
		const std::function<void()>& resizeRaster, ActivePresentationSlotRefs pptSlot,
		const std::function<void()>& markPptMutation)
	{
		const auto require = [](bool ok, const char* what, std::source_location where = std::source_location::current()) { (void)Inkeys::Testing::Record(ok, what, where);  if (!ok) throw std::runtime_error(what); };
		const auto size = window.Size();
		auto canvas = [&]() -> InkCanvas&
		{
			auto* page = document ? document->PageAt(pageIndex) : nullptr;
			auto* value = page ? page->FindCanvas(kDefaultDeviceKey) : nullptr;
			require(value != nullptr, "history fixture has a current canvas");
			return *value;
		};
		auto runtime = [&]() -> CanvasPageRuntimeState& { return pages[pageIndex]; };
		auto identity = [&]() -> HistoryCanvasIdentity { return {document->PageAt(pageIndex)->PageGuid(), kDefaultDeviceKey}; };
		using Command = CanvasCommandType;
		DirtyRegion dirty;
		const auto run = [&](std::initializer_list<Command> commands)
		{
			for (auto kind : commands)
			{
				CanvasCommand command; command.type = kind;
				window.EnqueueCanvasCommand(std::move(command));
			}
			dirty.Clear();
			consume(dirty);
			require(!window.HasPendingCanvasCommand(), "history command batch drained");
		};
		const auto recordItem = [&](RenderItemId item)
		{
			auto& state = runtime();
			state.beforeStates.push_back(state.rasterState);
			state.afterStates.push_back(allocate());
			state.rasterState = state.afterStates.back();
			RecordRuntimeAppend(state, item);
		};
		const auto append = [&](InkStroke stroke)
		{
			auto footprint = BuildStrokeTileFootprint(stroke);
			auto index = canvas().AppendStroke(std::move(stroke));
			auto item = footprint && index ? runtime().history.AppendStroke(*index, std::move(*footprint)) : std::nullopt;
			require(item.has_value(), "history fixture append");
			recordItem(*item);
			return *item;
		};
		const auto pen = [](float y, uint32_t rgb)
		{
			return InkStroke({StoredInkType::Pen, rgb, 0.7f, 0}, {{-400, y, 9}, {1250, y, 9}});
		};
		const auto fill = [&](InkHistoryGpuCache& cache, TileReadiness& state)
		{
			auto& history = runtime().history;
			TileEnsureContext context{&cache, identity(), key(), &canvas(), &history, canvas().Viewport(), size.width, size.height};
			auto visible = CollectVisibleCompositionTiles(history, context.viewport, size.width, size.height);
			RECT restored{};
			require(EnsureTilesReady(state, context, visible, history.Items().size(), restored) && state.missing.empty(),
				"history fixture completes pending strips");
		};
		const auto full = [&](InkRenderer& target, InkHistoryGpuCache& cache, TileReadiness& state, InkViewport view)
		{
			cache.DiscardCompositionCache();
			require(RefreshViewportL2(target, cache, state, key(), &canvas(), &runtime().history, view, size.width, size.height,
				ViewportRefreshMode::FullClear) == L2ViewportUpdate::Cleared, "history fixture full clear");
			fill(cache, state);
		};
		InkHistoryGpuCache referenceCache;
		require(referenceCache.Initialize(reference), "history reference GPU cache");
		const auto compare = [&]
		{
			TileReadiness referenceState;
			full(reference, referenceCache, referenceState, canvas().Viewport());
			require(pixels(renderer) == pixels(reference), "motion command frame differs from independent full replay");
		};

		using Rig = CanvasPanProbeRig;
		double time = 1000, hand = 0;
		uint32_t contact = 0, panTablet = Rig::kMouseTablet;
		CanvasPanInertiaOptions options; options.mouse = true;
		pan.SetInertiaOptions(options);
		pan.ObserveDisplay({});
		const auto qpc = [=](double ms) { return static_cast<int64_t>(ms * qpcFrequency / 1000.0); };
		const auto snap = [&](ContactPhase phase, double x, double y, double ms)
		{
			auto snapshot = Rig::Snap(phase, x, y, ms);
			snapshot.qpc = qpc(ms);
			return snapshot;
		};
		const auto step = [&]
		{
			const auto apply = [&](const InkViewport& next)
			{
				return RefreshViewportL2(renderer, gpu, readiness, key(), &canvas(), &runtime().history, next, size.width,
					size.height, ViewportRefreshMode::PanShift) != L2ViewportUpdate::Unchanged;
			};
			if (workspace == Bridge::Workspace::Whiteboard) navigate(qpc(time), apply);
			else
			{
				const auto sample = pan.Step(input, qpc(time), qpcFrequency, false,
					{static_cast<float>(size.width), static_cast<float>(size.height)});
				pan.ApplyToCanvas(canvas(), sample.contentDeltaPixels, apply);
			}
		};
		const auto advance = [&]
		{
			time += 8;
			if (pan.Phase() == CanvasPanPhase::Locked)
			{
				hand -= 4;
				require(input.PublishMove(panTablet, contact, snap(ContactPhase::Move, hand, 80, time)),
					"publish held drag movement");
			}
			step();
		};
		const auto release = [&]
		{
			time += 1;
			require(input.PublishUp(panTablet, contact, snap(ContactPhase::Up, hand, 80, time)),
				"publish terminal pan contact");
			step();
		};
		const auto start = [&](bool coast, InputDeviceType device = InputDeviceType::MouseLeft)
		{
			require(workspace != Bridge::Workspace::Whiteboard || window.SelectionMode(),
				"whiteboard pan fixture requires selection mode");
			time += 100;
			hand = 220;
			ContactRecord* record = nullptr;
			panTablet = device == InputDeviceType::Touch ? Rig::kTouchTablet : Rig::kMouseTablet;
			require(input.PublishDown(panTablet, ++contact, device,
				snap(ContactPhase::Down, hand, 80, time)), "seed contact pan");
			while (input.TryDequeue(record) && !record) input.AcknowledgeControlWake();
			require(record && record->ContactId() == contact, "dequeue pan Down");
			require(HandleSelectionDown(input, {record, record->Generation()}, true, Bridge::Workspace::Whiteboard,
				pan, {}), "route pan Down");
			step();
			for (int i = 0; i < 8; ++i) advance();
			if (coast) release();
			require(pan.Phase() == (coast ? CanvasPanPhase::Coasting : CanvasPanPhase::Locked), "expected fixture motion phase");
		};
		const auto expectAdvance = [&]
		{
			const auto before = canvas().Viewport();
			advance();
			require(canvas().Viewport().x != before.x, "viewport must advance after command");
			fill(gpu, readiness);
		};

		const auto switchWorkspace = [&](Bridge::Workspace destination)
		{
			CanvasCommand command; command.type = Command::SetWorkspace;
			command.workspace = static_cast<uint8_t>(destination);
			window.EnqueueCanvasCommand(std::move(command)); run({});
			require(workspace == destination, "history probe workspace switch");
		};
		switchWorkspace(Bridge::Workspace::Whiteboard);
		window.SetSelectionMode(true);
		append(pen(122, 0xb04123));
		draw3::shapes::ShapeObject original;
		original.id[0] = 0x62; original.kind = draw3::shapes::Kind::Circle;
		original.geometry.start = {446, 128}; original.geometry.radius = 24; original.style.width = 7;
		const auto shape = append(InkStroke({StoredInkType::Shape, 0, 1, 0}, {}, std::nullopt, original));
		require(ApplyRuntimeJournalCpu(canvas(), runtime(), false, [&] { return runtime().beforeStates[shape.index]; }),
			"hide shape before seeding Replace fixture");
		full(renderer, gpu, readiness, {0, 0, 1});
		run({Command::Redo});
		const auto shapeState = runtime().rasterState;
		require(gpu.FindHotPreimage(identity(), shape, key(), shapeState).has_value(), "static redo captures pre-Replace shape");
		auto edited = original;
		edited.geometry.start.x += 128;
		edited.revision = runtime().shapeRevisionAllocator.Next(edited.id, original.revision);
		require(CommitRuntimeShapeEditCpu(canvas(), runtime(), shape, original, edited, allocate).has_value(), "seed Replace");
		const auto erased = append(InkStroke({StoredInkType::Eraser, 0, 1, 0}, {{-400, 121, 4}, {1250, 121, 4}}));
		const auto ink = append(pen(148, 0x1669bc));
		for (bool coast : {false, true})
		{
			full(renderer, gpu, readiness, {0, 0, 1});
			if (!coast)
			{
				// 就绪表没有缺块时，旧栅格键仍不能授权写入。
				const auto capturedKey = readiness.rasterKey;
				++readiness.rasterKey.pipelineGeneration;
				RECT staleDirty{};
				const bool staleReady = ensure(runtime().history.Find(ink)->compositionTiles, runtime().history.Items().size(), staleDirty);
				readiness.rasterKey = capturedKey;
				require(!staleReady && IsEmptyRect(staleDirty), "stale empty readiness cannot authorize a write");
			}
			run({Command::Undo, Command::Redo});
			const auto inkState = runtime().rasterState;
			require(gpu.FindHotPreimage(identity(), ink, key(), inkState).has_value(), "static redo captures hidden ink at A");
			pan.ForgetExactViewport();
			start(coast);
			require(gpu.FindHotPreimage(identity(), ink, key(), inkState).has_value(), "drag and inertia preserve the hot ticket");
			// 平移后新窗口同时含部分有效块和完全缺失块，两者都在最后一笔足迹内。
			fill(gpu, readiness);
			const auto old = canvas().Viewport();
			const InkViewport next{old.x + 270, old.y - 11, 1};
			require(RefreshViewportL2(renderer, gpu, readiness, key(), &canvas(), &runtime().history,
				next, size.width, size.height, ViewportRefreshMode::PanShift) == L2ViewportUpdate::Shifted,
				"seed history strip shift");
			pan.ForgetExactViewport();
			bool partial = false, missing = false;
			for (const auto& entry : readiness.missing)
			{
				partial |= !IsEmptyRect(entry.validWorld);
				missing |= IsEmptyRect(entry.validWorld);
			}
			require(partial && missing, "fixture includes both partial and missing visible tiles");
			const auto staleHistory = runtime().history;
			TileEnsureContext queued{&gpu, identity(), key(), &canvas(), &staleHistory, canvas().Viewport(), size.width, size.height};
			queued.expectedGeneration = readiness.generation;
			const auto queuedTile = readiness.missing.front().tile;
			for (const auto cmd : {Command::Undo, Command::Undo, Command::Undo, Command::Redo, Command::Redo, Command::Redo})
			{
				const size_t cursor = runtime().operationCursor;
				const auto stamp = runtime().history.ContentStamp();
				const auto generation = readiness.generation;
				const auto phase = pan.Phase();
				const auto before = pixels(renderer);
				const auto id = runtime().operations[cmd == Command::Undo ? cursor - 1 : cursor].item;
				auto affected = runtime().history.Find(id)->compositionTiles;
				const auto historyHotBefore = gpu.Residency().hotEntries;
				const auto origin = renderer.L2Origin();
				require(origin.x && origin.y, "motion history starts in ring layout");
				run({cmd});
				require(renderer.L2Origin().x == origin.x && renderer.L2Origin().y == origin.y,
					"motion undo and redo keep both ring offsets");
				const size_t nextCursor = cmd == Command::Undo ? cursor - 1 : cursor + 1;
				require(runtime().operationCursor == nextCursor && pan.Phase() == phase, "ordinary history preserves motion and advances cursor");
				require(runtime().history.Find(ink)->visible == (nextCursor == 5) &&
					runtime().history.Find(erased)->visible == (nextCursor >= 4) &&
					canvas().Strokes()[1].Shape() && SameShapeSemantics(*canvas().Strokes()[1].Shape(), nextCursor >= 3 ? edited : original),
					"resulting history visibility and Replace geometry");
				require(runtime().history.ContentStamp() != stamp && readiness.generation != generation &&
					readiness.missing.empty(), "history commit invalidates stamp, retires old work and completes tiles");
				const auto after = pixels(renderer);
				if (cmd == Command::Undo && cursor == 5)
					require(lastHistoryClass == HistoryOperationClass::Mixed &&
						!gpu.FindHotPreimage(identity(), ink, key(), inkState), "moving mixed undo consumes its ticket");
				if (cmd == Command::Redo)
				{
					if (runtime().operations[cursor].kind == CanvasOperationKind::Replace)
						require(!lastHistoryRearmed && gpu.Residency().hotEntries == 0, "moving Replace redo discards prior tickets");
					else
						require(lastHistoryRearmed && gpu.Residency().hotEntries == historyHotBefore + 1 &&
							gpu.FindHotPreimage(identity(), id, key(), runtime().rasterState), "moving append redo rearms at the current viewport");
				}
				if (cmd == Command::Undo && cursor == 3)
					require(!gpu.FindHotPreimage(identity(), shape, key(), shapeState) && gpu.Residency().hotEntries == 0,
						"moving Replace undo discards prior tickets");
				require(after != before, "history test operation must visibly change L2");
				const auto rects = dirty.Rects();
				const auto& nextTiles = runtime().history.Find(id)->compositionTiles;
				affected.insert(affected.end(), nextTiles.begin(), nextTiles.end());
				std::sort(affected.begin(), affected.end());
				affected.erase(std::unique(affected.begin(), affected.end()), affected.end());
				const auto world = L2WorldViewport(canvas().Viewport(), size.width, size.height);
				// 热前像只回贴覆盖范围，按提交分类检查变化像素是否纳入脏区。
				const bool hotUndo = cmd == Command::Undo &&
					(lastHistoryClass == HistoryOperationClass::Hot || lastHistoryClass == HistoryOperationClass::Mixed);
				for (const auto tile : affected)
				{
					const RECT domain = L2ScreenRect(VisibleL2Tile(tile, world), world);
					for (LONG y = domain.top; y < domain.bottom; ++y)
						for (LONG x = domain.left; x < domain.right; ++x)
							if (!hotUndo || before[static_cast<size_t>(y) * size.width + x] != after[static_cast<size_t>(y) * size.width + x])
								require(std::any_of(rects.begin(), rects.end(), [&](const RECT& r) { return PtInRect(&r, {x, y}); }),
									"history dirty region covers the write");
				}
				compare();
				RECT ignored{};
				require(!RestoreMissingTile(readiness, queued, queuedTile, staleHistory.Items().size(), ignored, true) &&
					pixels(renderer) == after, "queued pre-command strip may not overwrite the undo");
				if (!coast && cmd == Command::Undo && cursor == 3)
				{
					require(historyHotBefore > 0, "moving Replace fixture had a ticket to discard");
					run({Command::Undo});
					require(lastHistoryClass == HistoryOperationClass::Cold, "undo after moving Replace is cold");
					compare();
					run({Command::Redo});
					compare();
				}
				expectAdvance();
			}
			// 两条命令在同一次 drain 中处理；从无 redo 开始，反序将使最后一笔不可见。
			run({Command::Undo, Command::Redo});
			require(runtime().operationCursor == 5 && runtime().history.Find(ink)->visible, "history FIFO in one batch");
			compare();
			if (!coast) release();
			pan.Stop("probe-finish-gesture");
		}

		start(true);
		CanvasCommand rejected; rejected.type = Command::Undo;
		rejected.shortcut = std::make_shared<Shortcuts::Request>();
		window.EnqueueCanvasCommand(std::move(rejected)); run({});
		require(runtime().operationCursor == 5 && pan.Phase() == CanvasPanPhase::Coasting, "stale shortcut preserves motion and history");
		shapes.construction = std::make_shared<ShapeConstructionRuntime>();
		auto& construction = *shapes.construction;
		construction.tool = {draw3::shapes::PresetKind::Polygon, draw3::shapes::CreationMode::Points};
		require(construction.session.Begin(construction.tool, construction.style, original.id) &&
			construction.session.ConfirmDrag({20,20},{20,20}), "start construction");
		run({Command::Undo});
		require(construction.session.Status().confirmedSteps == 0 && pan.Phase() == CanvasPanPhase::Coasting,
			"construction Back preserves motion");
		run({Command::Redo});
		require(construction.session.Status().confirmedSteps == 1 && runtime().operationCursor == 5 &&
			pan.Phase() == CanvasPanPhase::Coasting, "construction Forward preserves motion");
		shapes.construction.reset();
		lasers.emplace_back().operationSequence = allocate();
		BeginLaserContact(laserLife);
		run({Command::Undo});
		require(lasers.empty() && runtime().operationCursor == 5 && pan.Phase() == CanvasPanPhase::Coasting,
			"laser undo preserves motion and document");
		expectAdvance();
		run({Command::Clear});
		require(!pan.Active() && !runtime().history.LastVisibleItem(), "executed Clear stops motion");
		start(true); run({Command::Undo});
		require(!pan.Active() && runtime().history.LastVisibleItem() == ink, "cross-Clear restore stops motion");
		start(true); run({Command::Redo});
		require(!pan.Active() && !runtime().history.LastVisibleItem(), "Redo Clear stops motion");
		start(true); run({Command::NextPage});
		require(!pan.Active() && pageIndex == 1, "actual page change stops motion");
		start(true); run({Command::Undo, Command::Redo});
		require(pan.Phase() == CanvasPanPhase::Coasting && runtime().operationCursor == 0, "empty page history preserves motion");

		// 后续历史用例在独立的桌面画布中运行。
		window.SetSelectionMode(false);
		expectAdvance();
		require(pan.Phase() == CanvasPanPhase::Coasting, "mode switch alone keeps motion before the workspace command");
		switchWorkspace(Bridge::Workspace::Desktop);
		require(!pan.Active(), "actual workspace switch stops inertia even after leaving Move mode");
		window.SetSelectionMode(true);
		// 短笔迹始终在可见区内，静止重做为同一视口重新采集热前像。
		const auto local = append(InkStroke({StoredInkType::Pen, 0x328c72, 1, 0}, {{320, 100, 5}, {338, 108, 5}}));
		full(renderer, gpu, readiness, {0, 0, 1});
		pan.ForgetExactViewport();
		start(true);
		run({Command::Undo});
		require(!runtime().history.Find(local)->visible && lastHistoryClass == HistoryOperationClass::Cold,
			"fully visible moving undo is cold");
		pan.Stop("probe-finish-visible-history");
		require(renderer.NormalizeL2(), "restore static history layout");
		fill(gpu, readiness);
		run({Command::Redo});
		require(runtime().history.Find(local)->visible && lastHistoryClass == HistoryOperationClass::Cold,
			"static redo redraws and can rearm the preimage");
		const auto localState = runtime().rasterState;
		const auto findLocalPreimage = [&] { return gpu.FindHotPreimage(identity(), local, key(), localState); };
		const auto localPreimage = findLocalPreimage();
		const auto localResidency = gpu.Residency();
		const auto localDepth = gpu.ConsecutiveHotDepth(identity(), key(), localState);
		require(localPreimage && !localPreimage->tiles.empty() && localDepth > 0 &&
			localResidency.hotTiles >= localPreimage->tiles.size(), "redo leaves an accounted committed ticket");
		run({Command::Undo});
		require(!runtime().history.Find(local)->visible && lastHistoryClass == HistoryOperationClass::Hot,
			"fully visible same-viewport undo uses the rearmed preimage");
		const auto settledResidency = gpu.Residency();
		require(!findLocalPreimage() && settledResidency.hotEntries + 1 == localResidency.hotEntries &&
			settledResidency.hotTiles + localPreimage->tiles.size() == localResidency.hotTiles &&
			gpu.ConsecutiveHotDepth(identity(), key(), localState) == 0 &&
			gpu.ConsecutiveHotDepth(identity(), key(), runtime().rasterState) + 1 == localDepth,
			"successful static undo retires the ticket, heat depth and planner slots");

		// 视口左缘穿过同一 256 写域内的笔迹，仍须记作混合恢复。
		const auto settledView = canvas().Viewport();
		full(renderer, gpu, readiness, {330, 0, 1});
		run({Command::Redo});
		run({Command::Undo});
		require(!runtime().history.Find(local)->visible && lastHistoryClass == HistoryOperationClass::Mixed,
			"hot undo is mixed when the viewport clips the footprint inside one write domain");
		full(renderer, gpu, readiness, settledView);

		const auto remote = append(InkStroke({StoredInkType::Pen, 0x328c72, 1, 0}, {{2240, 64, 5}, {2250, 72, 5}}));
		start(true);
		const auto remotePixels = pixels(renderer);
		const auto visibleGeneration = readiness.generation;
		const auto remoteTile = runtime().history.Find(remote)->compositionTiles.front();
		const auto root = runtime().history.CompositionTree().RootNode();
		require(root.has_value(), "offscreen history has a composition root");
		const auto remoteGeneration = runtime().history.CompositionTree().TileGeneration(*root, remoteTile);
		run({Command::Undo});
		require(!runtime().history.Find(remote)->visible && dirty.Empty() && pixels(renderer) == remotePixels &&
			readiness.generation == visibleGeneration &&
			runtime().history.CompositionTree().TileGeneration(*root, remoteTile) != remoteGeneration,
			"offscreen undo invalidates tile generation without writing visible pixels");
		require(lastHistoryClass == HistoryOperationClass::Offscreen, "moving offscreen undo is classified separately");
		pan.Stop("probe-finish-offscreen-history");

		// 先让底层笔迹可见，再在它与撤回目标之间放入无效 strokeIndex，强制候选重放中途失败。
		append(pen(64, 0x4381bd));
		auto footprint = BuildStrokeTileFootprint(pen(64, 0x4381bd));
		require(footprint.has_value(), "failure fixture footprint");
		auto bad = runtime().history.AppendStroke(canvas().Strokes().size() + 10, *footprint);
		require(bad.has_value(), "inject invalid prior history item"); recordItem(*bad);
		const auto target = append(pen(68, 0xee7030));
		start(true);
		// 写入哨兵，使错误地保留旧像素与真正擦除可区分。
		const float sentinel[] = {0.1f, 0.2f, 0.3f, 1.0f};
		renderer.context->ClearRenderTargetView(renderer.layerL2RTV.Get(), sentinel); // 所有物理位置同色，保留环形。
		const auto beforeFailure = pixels(renderer);
		EnsureOperationJournal(runtime());
		const auto failedCursor = runtime().operationCursor;
		const auto failedStamp = runtime().history.ContentStamp(), failedToken = runtime().rasterState;
		run({Command::Undo});
		require(pan.Phase() == CanvasPanPhase::Coasting && runtime().operationCursor == failedCursor &&
			runtime().rasterState == failedToken && runtime().history.ContentStamp() == failedStamp &&
			runtime().history.Find(target)->visible && !runtime().history.LastRedoItem(), "failed history transaction remains uncommitted");
		require(!lastHistoryClass, "failed history transaction does not publish a committed class");
		const auto rolledBack = pixels(renderer);
		std::vector<uint8_t> affectedPixels(rolledBack.size());
		const auto world = L2WorldViewport(canvas().Viewport(), size.width, size.height);
		for (auto tile : runtime().history.Find(target)->compositionTiles)
		{
			const RECT rect = L2ScreenRect(VisibleL2Tile(tile, world), world);
			if (IsEmptyRect(rect) || !dirty.Intersects(rect)) continue;
			require(readiness.Missing(tile) && IsEmptyRect(readiness.Find(tile)->validWorld), "failed tile remains wholly Missing");
			for (LONG y = rect.top; y < rect.bottom; ++y)
				for (LONG x = rect.left; x < rect.right; ++x)
				{
					const auto index = static_cast<size_t>(y) * size.width + x;
					affectedPixels[index] = 1;
					require(beforeFailure[index] != 0 && rolledBack[index] == 0, "partial failed tile was not cleared");
				}
		}
		require(std::find(affectedPixels.begin(), affectedPixels.end(), 1) != affectedPixels.end(), "failure touched visible tiles");
		for (size_t i = 0; i < rolledBack.size(); ++i)
			if (!affectedPixels[i]) require(rolledBack[i] == beforeFailure[i], "rollback changed an unaffected pixel");

		// 通过控制器的真实 Down 与模型采样入口抢停，在任何抬笔/取样保底调用前检查原点。
		switchWorkspace(Bridge::Workspace::Whiteboard);
		run({Command::NextPage});
		append(pen(122, 0xb04123));
		full(renderer, gpu, readiness, {-39, -11, 1});
		pan.ForgetExactViewport();
		start(true);
		fill(gpu, readiness);
		require(renderer.L2Origin().x != 0, "pen-down fixture has a moving ring");
		window.SetSelectionMode(false);
		expectAdvance();
		require(pan.Phase() == CanvasPanPhase::Coasting, "switching to Pen without a Down preserves inertia");
		compare(); // 在独立设备建立正常布局的同一底图，再沿同一抬笔路径叠画。
		const auto beforePen = pixels(renderer);
		const auto restView = canvas().Viewport();
		const auto restBounds = ComputeRasterCacheBounds(restView, size.width, size.height);
		require(restBounds.has_value(), "compute pen interruption residency");
		const auto& baseTiles = runtime().history.Items().front().compositionTiles;
		const auto outside = std::find_if(baseTiles.begin(), baseTiles.end(), [&](SignedTileCoordinate tile)
		{
			return !RasterTileIntersects(tile, kCompositionTileSize, restBounds->residency);
		});
		require(outside != baseTiles.end(), "pen interruption fixture has an outside tile");
		const auto outsideTile = *outside;
		CompositionRestoreRequest outsideRequest{identity(), key(), &canvas(), &runtime().history, {}, 1,
			static_cast<float>(outsideTile.x) * kCompositionTileSize,
			static_cast<float>(outsideTile.y) * kCompositionTileSize, size.width, size.height};
		require(gpu.PrebuildCompositionTile(outsideRequest, outsideTile) &&
			gpu.CompositionPageForTesting(identity(), key(), outsideTile), "seed an outside node before drawing Down");
		window.SetActiveTool(DrawingTool::Pen);
		require(input.PublishDown(Rig::kPenTablet, ++contact, InputDeviceType::Pen,
			snap(ContactPhase::Down, 75, 235, ++time)), "publish drawing pen during inertia");
		ContactRecord* record = nullptr;
		while (input.TryDequeue(record) && !record) input.AcknowledgeControlWake();
		auto* stroke = record ? drawingDown(record) : nullptr;
		require(stroke && stroke->tool == DrawingTool::Pen && !pan.Active() &&
			renderer.L2Origin().x == 0 && renderer.L2Origin().y == 0 && pixels(renderer) == beforePen,
			"accepted pen stops motion and preserves normal pixels before writing");
		require(!serviceAtRest() && gpu.CompositionPageForTesting(identity(), key(), outsideTile),
			"an active pen yields maintenance and keeps the outside node");
		require(input.PublishMove(Rig::kPenTablet, contact, snap(ContactPhase::Move, 98, 235, time += 8)), "move drawing pen");
		drawingSample(*stroke);
		require(input.PublishUp(Rig::kPenTablet, contact, snap(ContactPhase::Up, 129, 235, time += 8)), "lift drawing pen");
		drawingSample(*stroke);
		require(stroke->ended && !stroke->cancelled, "controller consumed real pen terminal");
		auto commit = CommitRuntimeStoredStrokeCpu(*stroke, *document, pages, pageIndex, 0, StoredStrokeCommitMode::NormalUp, allocate);
		require(commit.has_value(), "commit first settled stroke after inertia");
		const auto viewport = canvas().Viewport();
		const auto settle = [&](InkRenderer& targetRenderer, const InkStroke& value, const InkViewport& view)
		{
			targetRenderer.ClearOperatorLayer(targetRenderer.layerL0);
			HighlighterGeometry highlighter;
			std::vector<InkPoint> points;
			const auto raster = DrawStoredStroke(value, targetRenderer,
				{&targetRenderer.layerL0, view.x, view.y, size.width, size.height}, points, highlighter);
			require(raster.succeeded && (IsEmptyRect(raster.dirty) ||
				targetRenderer.ApplyOperatorLayer(targetRenderer.layerL2RTV.Get(), targetRenderer.layerL0, raster.dirty)),
				"resolve ordered stroke");
			return !IsEmptyRect(raster.dirty);
		};
		require(settle(reference, canvas().Strokes()[commit->strokeIndex], viewport) &&
			settle(renderer, canvas().Strokes()[commit->strokeIndex], viewport), "resolve first settled stroke");
		const auto afterPen = pixels(renderer);
		require(afterPen != beforePen && afterPen[235 * size.width + 98] != beforePen[235 * size.width + 98],
			"first settled stroke changes pixels under the pen");
		require(afterPen == pixels(reference), "first settled stroke differs from normal-layout reference");
		input.Recycle(stroke->handle);
		// 离屏探针手动落定，须同步移出活动列表，后续命令才能出队。
		require(std::erase(active, stroke) == 1 && active.empty(), "retire settled fixture pen before static history");
		require(serviceAtRest(), "pen Up after stopping inertia re-arms maintenance");
		for (int step = 0; step < 32; ++step)
		{
			// 分页存储的异步完成唤醒没有主循环确认，先排掉，避免回收按待处理输入让出。
			record = nullptr;
			while (input.TryDequeue(record) && !record) input.AcknowledgeControlWake();
			require(!record, "no contact is pending during post-Up maintenance");
			if (!serviceAtRest()) break;
		}
		require(!gpu.CompositionPageForTesting(identity(), key(), outsideTile),
			"maintenance after the last Up evicts outside residency without another pan");
		// 下一段通过真实导航帧驱动白板平移，须恢复笔探针关闭的选择模式。
		window.SetSelectionMode(true);

		// 两侧窗边都切开 128 瓦片；重复和完全在窗外的足迹不增加槽位。
		const InkViewport staticView{-39, -11, 1};
		const std::array<SignedTileCoordinate, 6> footprintTiles{{{4, 0}, {-1, 0}, {5, 0}, {0, 0}, {-1, 0}, {-2, 0}}};
		const auto plan = PlanHotPreimageCapture(footprintTiles, staticView, size.width, size.height);
		const RECT leftCapture{-39, 0, 0, 128};
		const RECT rightCapture{512, 0, 536, 128};
		require(plan.tiles.size() == 3 && plan.tiles.front().rasterTile == SignedTileCoordinate{-1, 0} &&
			plan.tiles.back().rasterTile == SignedTileCoordinate{4, 0} &&
			EqualRect(&plan.tiles.front().validCaptureRect, &leftCapture) &&
			EqualRect(&plan.tiles.back().validCaptureRect, &rightCapture), "device-raster preimages clip negative tiles and dedupe");
		std::vector<SignedTileCoordinate> readDomains;
		AppendPreimageTiles(plan, readDomains);
		require(readDomains == std::vector<SignedTileCoordinate>{{-1, 0}, {0, 0}, {2, 0}},
			"preimage read domains cover only the planned capture rectangles");

		// 以逐项解析构建底图和参照，避免合成节点改变 BGRA8 的舍入顺序。
		const auto orderedReplay = [&](InkRenderer& targetRenderer, const InkViewport& view)
		{
			targetRenderer.ClearRTV(targetRenderer.layerL2RTV.Get(), kTransparentLayerClearColor);
			for (const auto& item : runtime().history.Items())
				if (item.visible) settle(targetRenderer, canvas().Strokes()[item.strokeIndex], view);
		};
		append(pen(80, 0x32639a));
		full(renderer, gpu, readiness, staticView);
		orderedReplay(renderer, staticView);
		for (const auto type : {StoredInkType::Pen, StoredInkType::Eraser})
		{
			const auto item = append(InkStroke({type, 0xc63328, type == StoredInkType::Pen ? 0.6f : 1.0f, 0},
				{{-25, 80, 4}, {525, 80, 4}}));
			require(ApplyRuntimeJournalCpu(canvas(), runtime(), false, [&] { return runtime().beforeStates[item.index]; }),
				"seed hidden static history item and its L2 predecessor");
			const auto before = pixels(renderer);
			run({Command::Redo});
			const auto after = pixels(renderer);
			const size_t row = 91u * size.width;
			require(runtime().history.Find(item)->visible && after[row + 20] != before[row + 20] &&
				after[row + size.width - 20] != before[row + size.width - 20],
				"static redo changes pixels in both clipped capture tiles");
			run({Command::Undo});
			orderedReplay(reference, staticView);
			require(!runtime().history.Find(item)->visible && lastHistoryClass == HistoryOperationClass::Hot &&
				pixels(renderer) == pixels(reference), type == StoredInkType::Pen ?
				"static hot pen undo equals ordered replay byte for byte" :
				"static hot eraser undo equals ordered replay byte for byte");
		}
		// 左上角的裁窗槽在两轴都不从瓦片原点起算；再裁一次，四个分片都要取各自的源盒。
		const std::array<SignedTileCoordinate, 1> cornerTile{{{-1, -1}}};
		const auto cornerCapture = PlanHotPreimageCapture(cornerTile, staticView, size.width, size.height);
		const RECT clipRaster{-36, -9, -3, -1};
		const RECT clipScreen{3, 2, 36, 10};
		const auto visibleItem = runtime().history.LastVisibleItem();
		require(visibleItem.has_value(), "ring preimage fixture has a visible item");
		std::vector<uint32_t> sourcePixels(static_cast<size_t>(size.width) * size.height);
		for (size_t i = 0; i < sourcePixels.size(); ++i)
			sourcePixels[i] = 0xff000000u | static_cast<uint32_t>(i + 1);
		const auto seedPreimage = [&](InkRenderer& target, InkHistoryGpuCache& cache)
		{
			require(target.NormalizeL2(), "prepare normalized capture");
			target.ClearRTV(target.layerL2RTV.Get(), kTransparentLayerClearColor);
			target.context->UpdateSubresource(target.layerL2Texture.Get(), 0, nullptr, sourcePixels.data(),
				static_cast<UINT>(size.width * sizeof(uint32_t)), 0);
			const auto capture = cache.CapturePreimage({ identity(), *visibleItem, key(), runtime().beforeStates[visibleItem->index],
				runtime().rasterState, cornerCapture });
			require(capture.status == HotPreimageCaptureStatus::Captured && capture.tileCount == 1 &&
				cache.CommitPreimage(capture.ticket), "capture one clipped corner tile on each renderer");
			target.ClearRTV(target.layerL2RTV.Get(), kTransparentLayerClearColor);
			return cache.FindHotPreimage(identity(), *visibleItem, key(), runtime().rasterState);
		};
		const auto ringPlan = seedPreimage(renderer, gpu);
		const auto normalPlan = seedPreimage(reference, referenceCache);
		require(ringPlan && normalPlan, "find both corner tickets");
		// 透明底图在任一原点下相同，可单独改变环形寻址而不改视口。
		renderer.AdvanceL2Origin(size.width - 17, size.height - 6);
		const auto ringOrigin = renderer.L2Origin();
		require(ringOrigin.x && ringOrigin.y && renderer.MapL2Rect(clipScreen).count == 4,
			"clipped paste crosses both L2 seams");
		const auto beforePaste = gpu.Residency();
		const auto ringPaste = gpu.PasteHotPreimage(*ringPlan, staticView, size.width, size.height, clipRaster);
		require(renderer.L2Origin().x == ringOrigin.x && renderer.L2Origin().y == ringOrigin.y,
			"hot paste must not normalize L2");
		gpu.SettleHotPreimage(ringPlan->entryId, false);
		const auto retained = gpu.FindHotPreimage(identity(), *visibleItem, key(), runtime().rasterState);
		const auto afterFailedSettle = gpu.Residency();
		require(retained && retained->entryId == ringPlan->entryId &&
			afterFailedSettle.hotEntries == beforePaste.hotEntries && afterFailedSettle.hotTiles == beforePaste.hotTiles,
			"pasted ticket and planner slots remain after failed settle");
		const auto normalPaste = referenceCache.PasteHotPreimage(*normalPlan, staticView, size.width, size.height, clipRaster);
		require(EqualRect(&ringPaste.dirty, &clipScreen) && EqualRect(&normalPaste.dirty, &clipScreen),
			"hot paste reports the same clipped screen dirty rectangle in either layout");
		require(renderer.NormalizeL2() && reference.NormalizeL2(), "normalize both L2 layouts after pasting");
		std::vector<uint32_t> expected(sourcePixels.size());
		for (LONG y = clipScreen.top; y < clipScreen.bottom; ++y)
			for (LONG x = clipScreen.left; x < clipScreen.right; ++x)
			{
				const size_t index = static_cast<size_t>(y) * size.width + x;
				expected[index] = sourcePixels[index];
			}
		require(pixels(renderer) == expected && pixels(reference) == expected,
			"ring and normalized pastes restore the same expected bytes, leaving pixels outside the clip clear");

		// 按物理顺序上传图案，再偏移原点，让采集域同时跨过横纵接缝。
		gpu.SettleHotPreimage(ringPlan->entryId, true);
		renderer.context->UpdateSubresource(renderer.layerL2Texture.Get(), 0, nullptr, sourcePixels.data(),
			static_cast<UINT>(size.width * sizeof(uint32_t)), 0);
		renderer.AdvanceL2Origin(ringOrigin.x, ringOrigin.y);
		require(cornerCapture.tiles.size() == 1, "ring capture fixture has one clipped tile");
		const RECT captureScreen = L2ScreenRect(cornerCapture.tiles.front().validCaptureRect,
			L2WorldViewport(staticView, size.width, size.height));
		require(renderer.MapL2Rect(captureScreen).count == 4, "capture tile crosses both L2 seams");
		const auto ringCapture = gpu.CapturePreimage({ identity(), *visibleItem, key(), runtime().beforeStates[visibleItem->index],
			runtime().rasterState, cornerCapture, true });
		require(ringCapture.status == HotPreimageCaptureStatus::Captured && ringCapture.tileCount == 1 &&
			renderer.L2Origin().x == ringOrigin.x && renderer.L2Origin().y == ringOrigin.y &&
			!gpu.FindHotPreimage(identity(), *visibleItem, key(), runtime().rasterState) &&
			gpu.CommitPreimage(ringCapture.ticket), "ring capture preserves origin and is visible only after commit");
		const auto capturedFromRing = gpu.FindHotPreimage(identity(), *visibleItem, key(), runtime().rasterState);
		require(capturedFromRing.has_value(), "find the committed ring capture");
		require(renderer.NormalizeL2(), "normalize L2 before pasting the ring capture");
		renderer.ClearRTV(renderer.layerL2RTV.Get(), kTransparentLayerClearColor);
		const auto capturedPaste = gpu.PasteHotPreimage(*capturedFromRing, staticView, size.width, size.height);
		require(EqualRect(&capturedPaste.dirty, &captureScreen), "ring capture paste covers the full valid rect");
		std::vector<uint32_t> expectedCapture(sourcePixels.size());
		// 直接用上传图案和环形原点计算期望值，避免复用环形读回的映射。
		for (LONG y = captureScreen.top; y < captureScreen.bottom; ++y)
			for (LONG x = captureScreen.left; x < captureScreen.right; ++x)
			{
				const LONG textureX = (x + ringOrigin.x) % size.width;
				const LONG textureY = (y + ringOrigin.y) % size.height;
				expectedCapture[static_cast<size_t>(y) * size.width + x] =
					sourcePixels[static_cast<size_t>(textureY) * size.width + textureX];
			}
		require(pixels(renderer) == expectedCapture, "ring capture restores the full pattern and leaves outside pixels clear");

		// 外接矩形相同也可能漏掉中间一列像素。
		const RECT coverageDomain{-8, -3, 8, 3};
		const std::array<RECT, 3> coverage{{{-8, -3, 0, 3}, {1, -3, 8, 3}, {0, -3, 1, 3}}};
		require(!HistoryRectCovered(coverageDomain, std::span<const RECT>(coverage).first(2)) &&
			HistoryRectCovered(coverageDomain, coverage), "coverage detects a hole inside the bounding rectangle");

		run({Command::NextPage});
		append(pen(80, 0x32639a));
		const auto shift = [&](const InkViewport& view)
		{
			require(RefreshViewportL2(renderer, gpu, readiness, key(), &canvas(), &runtime().history, view,
				size.width, size.height, ViewportRefreshMode::PanShift) == L2ViewportUpdate::Shifted, "shift hot undo fixture");
			pan.ForgetExactViewport();
		};
		const auto seedStroke = [&](InkStroke stroke)
		{
			const auto item = append(std::move(stroke));
			require(ApplyRuntimeJournalCpu(canvas(), runtime(), false, [&] { return runtime().beforeStates[item.index]; }),
				"seed hidden end of history");
			require(renderer.NormalizeL2(), "prepare normalized capture layout");
			full(renderer, gpu, readiness, staticView);
			orderedReplay(renderer, staticView);
			run({Command::Redo});
			require(runtime().history.Find(item)->visible &&
				gpu.FindHotPreimage(identity(), item, key(), runtime().rasterState).has_value(), "redo at A captures the actual hidden state");
			return item;
		};
		const auto seed = [&](StoredInkType type, float left, float right, float y = 100.0f)
		{
			return seedStroke(InkStroke({type, 0xc63328, type == StoredInkType::Pen ? 0.6f : 1.0f, 0},
				{{left, y, 4}, {right, y, 4}}));
		};
		const auto withinOnePerChannel = [](uint32_t actual, uint32_t expected)
		{
			for (int shiftBits = 0; shiftBits < 32; shiftBits += 8)
			{
				const int actualChannel = static_cast<int>((actual >> shiftBits) & 0xffu);
				const int expectedChannel = static_cast<int>((expected >> shiftBits) & 0xffu);
				if (std::abs(actualChannel - expectedChannel) > 1) return false;
			}
			return true;
		};
		const auto assertOrdered = [&]
		{
			orderedReplay(reference, canvas().Viewport());
			const auto actual = pixels(renderer);
			const auto expected = pixels(reference);
			// 平移保留旧光栅结果，缺块经合成补齐；两者与整屏逐项重放的 BGRA8 值可能相差 1。
			require(std::equal(actual.begin(), actual.end(), expected.begin(), expected.end(), withinOnePerChannel),
				"pan undo differs from ordered full replay at B");
		};
		const auto expectUndo = [&](RenderItemId item, HistoryOperationClass expected)
		{
			const auto state = runtime().rasterState;
			const auto origin = renderer.L2Origin();
			const auto before = pixels(renderer);
			run({Command::Undo});
			require(lastHistoryClass == expected && !runtime().history.Find(item)->visible, "undo uses expected domain classification");
			require(!gpu.FindHotPreimage(identity(), item, key(), state), "committed undo settles its ticket even without a hot write");
			require(renderer.L2Origin().x == origin.x && renderer.L2Origin().y == origin.y, "undo preserves L2 ring origin");
			const auto after = pixels(renderer);
			if (expected == HistoryOperationClass::Offscreen)
				require(dirty.Empty() && after == before, "offscreen matched undo writes no screen pixels");
			const auto written = dirty.Rects();
			for (size_t i = 0; i < after.size(); ++i)
			{
				if (after[i] == before[i]) continue;
				const POINT point{ static_cast<LONG>(i % size.width), static_cast<LONG>(i / size.width) };
				require(std::any_of(written.begin(), written.end(), [&](const RECT& rect) { return PtInRect(&rect, point); }),
					"undo dirty covers every changed pixel");
			}
			fill(gpu, readiness);
			assertOrdered();
		};
		{
			// 先将两个目标落定在同一视口，停到右侧后只保留与新驻留范围相交的前像。
			gpu.DiscardHotPreimages();
			const auto coldItem = seed(StoredInkType::Pen, -26, -12, 190);
			const auto coldToken = runtime().rasterState;
			const auto hotItem = seed(StoredInkType::Pen, 349, 368, 190);
			const auto hotToken = runtime().rasterState;
			const auto coldBefore = gpu.FindHotPreimage(identity(), coldItem, key(), coldToken);
			const auto hotBefore = gpu.FindHotPreimage(identity(), hotItem, key(), hotToken);
			require(coldBefore && !coldBefore->tiles.empty() && hotBefore && !hotBefore->tiles.empty() &&
				gpu.ConsecutiveHotDepth(identity(), key(), hotToken) == 2, "two live preimages before pan");

			const InkViewport restView{ staticView.x + 256.0f, staticView.y, 1 };
			shift(restView);
			fill(gpu, readiness);
			require(renderer.NormalizeL2(), "normalize residency history fixture at rest");
			const auto bounds = ComputeRasterCacheBounds(restView, size.width, size.height);
			require(bounds.has_value(), "compute residency history fixture bounds");
			const auto before = gpu.Residency(identity(), key(), *bounds);
			require(before.outsideHotTiles == coldBefore->tiles.size(), "only the left preimage is outside residency");
			for (int step = 0; step < 64 && gpu.EvictOutsideResidency(identity(), key(), runtime().history, *bounds, {}); ++step) {}
			const auto after = gpu.Residency(identity(), key(), *bounds);
			const auto coldAfter = gpu.FindHotPreimage(identity(), coldItem, key(), coldToken);
			const auto hotAfter = gpu.FindHotPreimage(identity(), hotItem, key(), hotToken);
			require(after.outsideHotTiles == 0 && after.hotTiles == hotBefore->tiles.size() &&
				after.hotEntries == before.hotEntries && after.undoPages == before.undoPages && after.undoBytes == before.undoBytes &&
				coldAfter && coldAfter->tiles.empty() && hotAfter && hotAfter->tiles.size() == hotBefore->tiles.size() &&
				gpu.ConsecutiveHotDepth(identity(), key(), hotToken) == 1, "stationary eviction keeps inside slots and empty ticket metadata");
			expectUndo(hotItem, HistoryOperationClass::Hot);

			full(renderer, gpu, readiness, staticView);
			orderedReplay(renderer, staticView);
			expectUndo(coldItem, HistoryOperationClass::Cold);
		}
		const auto expectMovingRedo = [&](RenderItemId item, bool rearmed)
		{
			const auto origin = renderer.L2Origin();
			const auto phase = pan.Phase();
			require(pan.Active() && (origin.x || origin.y), "redo fixture starts in motion in ring layout");
			run({Command::Redo});
			require(runtime().history.Find(item)->visible && lastHistoryClass == HistoryOperationClass::Cold &&
				lastHistoryRearmed == rearmed &&
				gpu.FindHotPreimage(identity(), item, key(), runtime().rasterState).has_value() == rearmed,
				"moving redo publishes only a committed preimage");
			require(pan.Phase() == phase && renderer.L2Origin().x == origin.x && renderer.L2Origin().y == origin.y,
				"moving redo preserves motion and L2 ring origin");
		};
		const auto repeatMovingUndo = [&](RenderItemId item, HistoryOperationClass expected)
		{
			expectUndo(item, expected);
			auto first = pixels(renderer);
			expectMovingRedo(item, true);
			expectUndo(item, expected);
			const auto second = pixels(renderer);
			// 同一视口的热贴回区必须还原第一次撤回的原字节。
			for (const RECT& rect : dirty.Rects())
				for (LONG y = rect.top; y < rect.bottom; ++y)
					for (LONG x = rect.left; x < rect.right; ++x)
					{
						const size_t index = static_cast<size_t>(y) * size.width + x;
						require(first[index] == second[index], "moving redo captures the first undo pixels");
					}
			return first;
		};
		// 重做笔迹下方和错读位置各有不同颜色的底笔。
		append(pen(48, 0x9a6326));
		auto targetItem = seed(StoredInkType::Pen, 20, 44, 80);
		pan.ForgetExactViewport();
		start(false);
		shift({-23, 21, 1});
		fill(gpu, readiness);
		const auto hotOrigin = renderer.L2Origin();
		require(hotOrigin.x == 16 && hotOrigin.y == 32, "moving hot redo has the expected two-axis ring origin");
		const auto firstUndo = repeatMovingUndo(targetItem, HistoryOperationClass::Hot);
		const RECT hotView = L2WorldViewport(canvas().Viewport(), size.width, size.height);
		const RECT overlapPixel = L2ScreenRect({32, 80, 33, 81}, hotView);
		const auto correctPixel = firstUndo[static_cast<size_t>(overlapPixel.top) * size.width + overlapPixel.left];
		// 若直接读取屏幕坐标，实际取到的是屏幕坐标减去环形原点处的底笔。
		const auto wrongPixel = firstUndo[static_cast<size_t>(overlapPixel.top - hotOrigin.y) * size.width +
			(overlapPixel.left - hotOrigin.x)];
		require((correctPixel >> 24) != 0 && (wrongPixel >> 24) != 0 && !withinOnePerChannel(correctPixel, wrongPixel),
			"moving redo fixture distinguishes overlapping ink from the misaddressed ink");
		release();
		pan.Stop("probe-hot-drag");

		// 其余运动撤回用例继续使用单笔底图。橡皮横跨 x=0 的冷热接缝。
		run({Command::NextPage});
		append(pen(80, 0x32639a));
		targetItem = seed(StoredInkType::Pen, -25, 35);
		start(true);
		shift({0, -8, 1});
		fill(gpu, readiness);
		repeatMovingUndo(targetItem, HistoryOperationClass::Mixed);
		pan.Stop("probe-partly-offscreen");

		targetItem = seed(StoredInkType::Pen, -60, -20);
		shift({-80, -8, 1});
		require(renderer.NormalizeL2(), "settle cold viewport");
		fill(gpu, readiness);
		expectUndo(targetItem, HistoryOperationClass::Cold);

		targetItem = seed(StoredInkType::Pen, -28, -15);
		start(true);
		shift({10, -8, 1});
		fill(gpu, readiness);
		expectUndo(targetItem, HistoryOperationClass::Offscreen);
		pan.Stop("probe-offscreen-ticket");

		targetItem = seed(StoredInkType::Eraser, -65, 45, 80);
		start(true);
		shift({-80, -8, 1});
		fill(gpu, readiness);
		expectUndo(targetItem, HistoryOperationClass::Mixed);
		pan.Stop("probe-eraser-seam");

		targetItem = seed(StoredInkType::Pen, -25, 40);
		shift({-24, -8, 1});
		fill(gpu, readiness);
		shift(staticView);
		require(renderer.NormalizeL2(), "settle round-trip viewport");
		fill(gpu, readiness);
		expectUndo(targetItem, HistoryOperationClass::Hot);

		targetItem = seed(StoredInkType::Pen, -25, 40);
		shift({-55, -11, 1});
		require(renderer.NormalizeL2(), "settle partially valid viewport");
		const auto partialTile = readiness.Find({-1, 0});
		require(partialTile != readiness.missing.end() && partialTile->tile == SignedTileCoordinate{-1, 0} &&
			!IsEmptyRect(partialTile->validWorld), "fixture has a partial tile outside the target footprint");
		expectUndo(targetItem, HistoryOperationClass::Mixed);
		run({Command::Redo});
		const auto makeMissing = [&]
		{
			renderer.ClearRTV(renderer.layerL2RTV.Get(), kTransparentLayerClearColor);
			readiness.Reset(key(), CollectVisibleCompositionTiles(runtime().history, canvas().Viewport(), size.width, size.height));
		};
		makeMissing();
		expectUndo(targetItem, HistoryOperationClass::Cold);
		makeMissing();
		run({Command::Redo});
		fill(gpu, readiness);
		assertOrdered();
		expectUndo(targetItem, HistoryOperationClass::Hot);

		start(true);
		shift({-55, -19, 1});
		const auto makeMovingRedoMissing = [&]
		{
			// 故意抹去隐藏态底笔，直接清纹理以保留环形原点。
			const float transparent[4]{};
			renderer.context->ClearRenderTargetView(renderer.layerL2RTV.Get(), transparent);
			readiness.Reset(key(), CollectVisibleCompositionTiles(runtime().history, canvas().Viewport(), size.width, size.height));
			require(readiness.Missing({0, 0}), "redo preimage includes a missing domain with underlying ink");
		};
		makeMovingRedoMissing();
		const auto restoresBeforeRedo = gpu.CompositionRestoreCount();
		expectMovingRedo(targetItem, true);
		require(gpu.CompositionRestoreCount() > restoresBeforeRedo + 1, "moving redo restores hidden domains before candidate redraw");
		expectUndo(targetItem, HistoryOperationClass::Hot);

		makeMovingRedoMissing();
		redoTestFailure = MovingRedoTestFailure::Readiness;
		expectMovingRedo(targetItem, false);
		redoTestFailure = MovingRedoTestFailure::None;
		expectUndo(targetItem, HistoryOperationClass::Cold);

		gpu.DiscardHotPreimages();
		gpu.SetUndoPageAllocationFailureForTesting(true);
		expectMovingRedo(targetItem, false);
		gpu.SetUndoPageAllocationFailureForTesting(false);
		const auto failedCapture = gpu.Residency();
		require(!failedCapture.undoPages && !failedCapture.hotEntries && !failedCapture.hotTiles,
			"failed allocation returns the planner reservation");
		expectUndo(targetItem, HistoryOperationClass::Cold);

		const size_t captureSlots = PlanHotPreimageCapture(runtime().history.Find(targetItem)->undoTiles,
			canvas().Viewport(), size.width, size.height).tiles.size();
		gpu.SetUndoPolicy({captureSlots * kUndoTileBytes});
		gpu.ThrowBeforeUndoCapturePublishForTesting();
		expectMovingRedo(targetItem, false);
		const auto thrownCapture = gpu.Residency();
		require(captureSlots && thrownCapture.undoSlices == captureSlots && !thrownCapture.hotEntries &&
			!thrownCapture.hotTiles, "throwing capture cancels the planner ticket");
		const auto redoPixels = pixels(renderer);
		expectUndo(targetItem, HistoryOperationClass::Cold);
		// 池刚好够此次采集，重试能重新采集意味着异常前取用的物理槽全部归还。
		expectMovingRedo(targetItem, true);
		require(pixels(renderer) == redoPixels, "exception and successful capture produce identical redo pixels");
		expectUndo(targetItem, HistoryOperationClass::Hot);
		gpu.SetUndoPolicy({});

		const auto redoOrigin = renderer.L2Origin();
		const auto redoCursor = runtime().operationCursor;
		const auto redoStamp = runtime().history.ContentStamp();
		const auto redoBeforeToken = runtime().rasterState;
		const auto redoAfterToken = runtime().afterStates[targetItem.index];
		redoTestFailure = MovingRedoTestFailure::Transaction;
		run({Command::Redo});
		redoTestFailure = MovingRedoTestFailure::None;
		const auto failedRedo = gpu.Residency();
		require(failedRedo.undoPages > 0 && !failedRedo.hotEntries && !failedRedo.hotTiles && !lastHistoryRearmed &&
			!lastHistoryClass && !gpu.FindHotPreimage(identity(), targetItem, key(), redoAfterToken),
			"failed candidate cancels the captured ticket and frees the planner slots");
		require(runtime().operationCursor == redoCursor && runtime().history.ContentStamp() == redoStamp &&
			runtime().rasterState == redoBeforeToken && runtime().afterStates[targetItem.index] == redoAfterToken &&
			runtime().history.LastRedoItem() == targetItem && !runtime().history.Find(targetItem)->visible &&
			renderer.L2Origin().x == redoOrigin.x && renderer.L2Origin().y == redoOrigin.y,
			"failed moving redo preserves the original history and ring origin");
		expectMovingRedo(targetItem, true);
		expectUndo(targetItem, HistoryOperationClass::Hot);
		pan.Stop("probe-moving-redo");

		targetItem = seed(StoredInkType::Pen, -65, 45);
		start(true);
		shift({-80, -8, 1});
		fill(gpu, readiness);
		const auto beforeRollback = pixels(renderer);
		const auto rollbackViewport = canvas().Viewport();
		const RECT rollbackView = L2WorldViewport(rollbackViewport, size.width, size.height);
		const RECT rolledBackDomain = L2ScreenRect(VisibleL2Tile({0, 0}, rollbackView), rollbackView);
		// 整屏落笔与瓦片重绘的 2×2 像素组不同，笔帽的 fwidth 抗锯齿会变。用独立合成池重放原历史。
		TileReadiness referenceReadiness;
		full(reference, referenceCache, referenceReadiness, rollbackViewport);
		const auto originalComposition = pixels(reference);
		const auto savedTicket = gpu.FindHotPreimage(identity(), targetItem, key(), runtime().rasterState);
		const auto savedCursor = runtime().operationCursor;
		const auto savedStamp = runtime().history.ContentStamp();
		const auto savedToken = runtime().rasterState;
		failUndoAfterHot = true;
		run({Command::Undo});
		failUndoAfterHot = false;
		const auto retryTicket = gpu.FindHotPreimage(identity(), targetItem, key(), savedToken);
		require(savedTicket && retryTicket && savedTicket->entryId == retryTicket->entryId && !lastHistoryClass &&
			runtime().operationCursor == savedCursor && runtime().history.ContentStamp() == savedStamp &&
			runtime().rasterState == savedToken && runtime().history.Find(targetItem)->visible,
			"mid-transaction rollback keeps the original history and ticket");
		const auto afterRollback = pixels(renderer);
		const auto rollbackDirty = dirty.Rects();
		for (size_t i = 0; i < afterRollback.size(); ++i)
		{
			const POINT pixel{ static_cast<LONG>(i % size.width), static_cast<LONG>(i / size.width) };
			if (PtInRect(&rolledBackDomain, pixel))
			{
				require(afterRollback[i] == originalComposition[i], "rollback domain differs from original composition");
				require(std::any_of(rollbackDirty.begin(), rollbackDirty.end(), [&](const RECT& rect) { return PtInRect(&rect, pixel); }),
					"rollback reports its full screen write domain");
			}
			else
				require(afterRollback[i] == beforeRollback[i], "rollback changes pixels outside its write domain");
		}
		expectUndo(targetItem, HistoryOperationClass::Mixed);
		pan.Stop("probe-rollback");

		targetItem = seed(StoredInkType::Pen, 20, 44);
		const auto beforeResize = key();
		const auto resizeToken = runtime().rasterState;
		// 保留旧票据，单独验证 Resize 的栅格代次足以阻止复用；读回仍使用原始探针尺寸。
		require(renderer.Resize(nullptr, size.width + 1, size.height) &&
			renderer.Resize(nullptr, size.width, size.height), "offscreen renderer resize");
		++rasterGeneration;
		full(renderer, gpu, readiness, staticView);
		require(gpu.FindHotPreimage(identity(), targetItem, beforeResize, resizeToken) &&
			!gpu.FindHotPreimage(identity(), targetItem, key(), resizeToken), "resize key rejects the old ticket");
		run({Command::Undo});
		require(lastHistoryClass == HistoryOperationClass::Cold, "undo after resize is cold");
		assertOrdered();

		targetItem = seed(StoredInkType::Pen, 20, 44);
		const auto whiteboardPage = pageIndex;
		run({Command::NextPage});
		require(pageIndex != whiteboardPage && gpu.Residency().hotEntries == 0, "whiteboard flip discards the hot cache");
		run({Command::PreviousPage});
		require(pageIndex == whiteboardPage, "return to the whiteboard capture page");
		fill(gpu, readiness);
		expectUndo(targetItem, HistoryOperationClass::Cold);

		targetItem = seed(StoredInkType::Pen, 20, 44);
		const auto clearTarget = canvas().Strokes()[runtime().history.Find(targetItem)->strokeIndex];
		run({Command::Clear});
		require(!runtime().history.LastVisibleItem() && gpu.Residency().hotEntries == 0, "clear empties the page and discards the hot cache");
		run({Command::Undo});
		// 若保存回执已释放内存快照，继续消费跨 Clear 的读盘回执。
		const auto clearRestoreDeadline = GetTickCount64() + 5000;
		while (runtime().intervalLoadPending && GetTickCount64() < clearRestoreDeadline)
		{
			Sleep(1);
			run({});
		}
		// 快照只保存可见笔迹，恢复后需用重新分配的历史项 ID。
		const auto restoredTarget = runtime().history.LastVisibleItem();
		require(!runtime().intervalLoadPending && restoredTarget.has_value(), "restore page across Clear");
		const auto* restoredItem = runtime().history.Find(*restoredTarget);
		require(restoredItem && restoredItem->visible && restoredItem->strokeIndex < canvas().Strokes().size(),
			"Clear undo restores a visible stroke");
		const auto& restoredStroke = canvas().Strokes()[restoredItem->strokeIndex];
		const auto actualPoints = restoredStroke.Points(), expectedPoints = clearTarget.Points();
		require(restoredStroke.Style().inkType == clearTarget.Style().inkType &&
			restoredStroke.Style().fallbackRgb == clearTarget.Style().fallbackRgb &&
			std::equal(actualPoints.begin(), actualPoints.end(), expectedPoints.begin(), expectedPoints.end(),
				[](const StoredInkPoint& a, const StoredInkPoint& b) { return a.x == b.x && a.y == b.y && a.width == b.width; }),
			"Clear undo restores the target stroke");
		fill(gpu, readiness);
		// 取线段内部像素，避开分块重绘时笔帽的 fwidth 差异。
		const RECT clearView = L2WorldViewport(canvas().Viewport(), size.width, size.height);
		require(PtInRect(&clearView, {32, 100}), "Clear target center is in the viewport");
		const auto center = L2ScreenRect({32, 100, 33, 101}, clearView);
		const size_t centerIndex = static_cast<size_t>(center.top) * size.width + center.left;
		require(pixels(renderer)[centerIndex] != 0, "Clear undo renders the target stroke");
		expectUndo(*restoredTarget, HistoryOperationClass::Cold);
		require(pixels(renderer)[centerIndex] == 0, "cold undo removes the restored target stroke");

		run({Command::NextPage});
		const size_t hotLimit = UndoCachePolicy{}.maxEntries;
		std::vector<RenderItemId> fifoItems;
		for (size_t i = 0; i < hotLimit + 3; ++i)
			fifoItems.push_back(append(InkStroke({StoredInkType::Pen, 0x32639a, 0.6f, 0}, {{20, 100, 4}, {44, 100, 4}})));
		for (auto item = fifoItems.rbegin(); item != fifoItems.rend(); ++item)
		{
			const auto beforeState = runtime().beforeStates[item->index];
			require(ApplyRuntimeJournalCpu(canvas(), runtime(), false, [beforeState] { return beforeState; }), "prepare redo queue");
		}
		full(renderer, gpu, readiness, staticView);
		pan.ForgetExactViewport();
		start(true);
		shift({-24, -8, 1});
		const auto fifoOrigin = renderer.L2Origin();
		for (size_t i = 0; i < fifoItems.size(); ++i)
		{
			CanvasCommand command; command.type = Command::Redo;
			window.EnqueueCanvasCommand(std::move(command));
		}
		run({});
		size_t expectedFifoTiles = 0;
		for (size_t i = 0; i < fifoItems.size(); ++i)
		{
			const auto item = fifoItems[i];
			const auto* redone = runtime().history.Find(item);
			const auto ticket = gpu.FindHotPreimage(identity(), item, key(), runtime().afterStates[item.index]);
			const bool retained = i >= fifoItems.size() - hotLimit;
			require(redone->visible && ticket.has_value() == retained, "redo batch retains only the newest FIFO tickets");
			if (retained)
			{
				const auto planned = PlanHotPreimageCapture(redone->undoTiles, canvas().Viewport(), size.width, size.height);
				require(ticket->tiles.size() == planned.tiles.size(), "retained redo accounts for every planned slot");
				expectedFifoTiles += planned.tiles.size();
			}
		}
		const auto fifoResidency = gpu.Residency();
		require(runtime().operationCursor == fifoItems.size() && lastHistoryRearmed &&
			fifoResidency.hotEntries == hotLimit && fifoResidency.hotTiles == expectedFifoTiles &&
			gpu.ConsecutiveHotDepth(identity(), key(), runtime().rasterState) == hotLimit &&
			renderer.L2Origin().x == fifoOrigin.x && renderer.L2Origin().y == fifoOrigin.y,
			"redo batch preserves FIFO entry and slot budgets and the ring origin");
		pan.Stop("probe-moving-redo-fifo");

		run({Command::NextPage});
		{
			// 目标在第三个叶；前两个叶在候选与原历史中共享键。第二个叶抛异常时第一个仍被 pin。
			for (uint32_t i = 0; i < 2 * kCompositionLeafItemCount; ++i)
			{
				const float x = i % kCompositionLeafItemCount == 0 ? 20.0f : 1200.0f;
				const float y = i < kCompositionLeafItemCount ? 50.0f : 80.0f;
				append(InkStroke({StoredInkType::Pen, 0x32639a, 0.7f, 0}, {{x, y, 8}, {x + 40, y, 8}}));
			}
			const auto item = append(InkStroke({StoredInkType::Pen, 0xc63328, 0.6f, 0}, {{20, 110, 8}, {60, 110, 8}}));
			require(item.index == 2 * kCompositionLeafItemCount, "rollback fixture starts on an empty page");
			full(renderer, gpu, readiness, staticView);
			const auto original = pixels(renderer);
			const auto builtNodes = gpu.Residency().residentNodes;
			gpu.DiscardCompositionCache();
			const auto firstBuild = gpu.NextCompositionBuildKey();
			// 新页延迟构建操作日志，先初始化再记录撤回前的游标。
			EnsureOperationJournal(runtime());
			const auto cursor = runtime().operationCursor;
			gpu.ThrowOnCompositionRegistrationForTesting(2);
			run({Command::Undo});
			require(!lastHistoryClass && runtime().operationCursor == cursor && runtime().history.Find(item)->visible &&
				readiness.AllReadyFor(key()), "node build exception rolls back the undo");
			require(pixels(renderer) == original && gpu.NextCompositionBuildKey() == firstBuild + builtNodes + 1,
				"rollback rebuilds the interrupted node and restores original pixels");

			const auto outside = ComputeRasterCacheBounds({1200, 0, 1}, size.width, size.height);
			require(outside && gpu.EvictOutsideResidency(identity(), key(), runtime().history, *outside, {}) == builtNodes &&
				!gpu.Residency().residentNodes, "exception releases the earlier child's pin");
			require(gpu.ReleaseEmptyPageAtRest() && !gpu.Residency().compositionPages,
				"interrupted build leaves no physical slot behind");
		}

		run({Command::NextPage});
		for (int i = 0; i < 953; ++i)
			append(InkStroke({StoredInkType::Pen, 0x32639a, 1, 0}, {{2500, 100, 4}, {2520, 100, 4}}));
		targetItem = seed(StoredInkType::Pen, 20, 44);
		const double started = GetQpcTimeMilliseconds();
		run({Command::Undo});
		const double elapsed = GetQpcTimeMilliseconds() - started;
		require(lastHistoryClass == HistoryOperationClass::Hot && !runtime().history.Find(targetItem)->visible, "heavy page undo is all hot");
		std::printf("[Draw3.PanShiftTest] static all-hot undo: 953 prior strokes, cpu-ms=%.3f\n", elapsed);

		const std::array diagonalStyles{
			StoredInkStyle{StoredInkType::Pen, 0xc63328, 1.0f, 0},
			StoredInkStyle{StoredInkType::Pen, 0xc63328, 0.6f, 0},
			StoredInkStyle{StoredInkType::Eraser, 0, 1.0f, 0},
		};
		for (const auto& style : diagonalStyles)
		{
			run({Command::NextPage});
			if (style.opacity < 1.0f || style.inkType == StoredInkType::Eraser)
				append(InkStroke({StoredInkType::Pen, 0x32639a, 0.7f, 0}, {{64, 180, 9}, {505, 180, 9}}));

			require(!pan.Active(), "diagonal preimage capture starts at rest");
			const auto item = seedStroke(InkStroke(style, {{36, 32, 4}, {520, 400, 4}}));
			require(lastHistoryRearmed, "static diagonal redo re-arms hot undo");
			const auto& diagonal = *runtime().history.Find(item);
			// 这两个 128 瓦片都在写域 (1, 0) 内，但斜线只经过左边一块。
			constexpr SignedTileCoordinate omitted{3, 1};
			constexpr LONG tileSize = static_cast<LONG>(kUndoTileSize);
			const RECT omittedRect{omitted.x * tileSize, omitted.y * tileSize,
				(omitted.x + 1) * tileSize, (omitted.y + 1) * tileSize};
			const auto& bounds = diagonal.pixelBounds;
			require(bounds.left <= omittedRect.left && bounds.top <= omittedRect.top &&
				bounds.right >= omittedRect.right && bounds.bottom >= omittedRect.bottom &&
				std::binary_search(diagonal.compositionTiles.begin(), diagonal.compositionTiles.end(), SignedTileCoordinate{1, 0}) &&
				std::binary_search(diagonal.undoTiles.begin(), diagonal.undoTiles.end(), SignedTileCoordinate{2, 1}) &&
				!std::binary_search(diagonal.undoTiles.begin(), diagonal.undoTiles.end(), omitted),
				"diagonal footprint leaves an uncaptured subtile inside its bbox and write domain");

			// 两轴移动偶数像素，保留抗锯齿的 2×2 像素组对齐。
			shift({staticView.x + 4, staticView.y + 4, 1});
			fill(gpu, readiness);
			const RECT view = L2WorldViewport(canvas().Viewport(), size.width, size.height);
			const RECT crossing = L2ScreenRect({231, 180, 232, 181}, view);
			const size_t pixel = static_cast<size_t>(crossing.top) * size.width + crossing.left;
			const auto redonePixel = pixels(renderer)[pixel];
			expectUndo(item, HistoryOperationClass::Hot);
			require(pixels(renderer)[pixel] != redonePixel, "hot diagonal undo changes the stroke at the probe pixel");
		}

		// 用真实绘制触摸抢停仍按着的平移触点，再验证旧触点的 Move/Up 与落笔像素。
		run({Command::NextPage});
		full(renderer, gpu, readiness, {0, 0, 1});
		start(false, InputDeviceType::Touch);
		const auto heldContact = contact;
		window.SetSelectionMode(false);
		expectAdvance();
		require(pan.Phase() == CanvasPanPhase::Locked && pan.TouchPanHeld(),
			"the original Touch still owns the drag in drawing mode");
		const auto fixedView = canvas().Viewport();
		const auto viewIsFixed = [&]
		{
			const auto current = canvas().Viewport();
			return current.x == fixedView.x && current.y == fixedView.y;
		};
		const auto beforeTouch = pixels(renderer);
		require(input.PublishDown(Rig::kTouchTablet, ++contact, InputDeviceType::Touch,
			snap(ContactPhase::Down, 75, 235, ++time)), "publish drawing Touch beside the held pan");
		record = nullptr;
		while (input.TryDequeue(record) && !record) input.AcknowledgeControlWake();
		auto* touchStroke = record ? drawingDown(record) : nullptr;
		require(touchStroke && touchStroke->tool == DrawingTool::Pen && !pan.Active() &&
			pan.HasSuppressedContacts() && !pan.TouchPanHeld() && viewIsFixed() &&
			renderer.L2Origin().x == 0 && renderer.L2Origin().y == 0,
			"new Touch routes to ink and immediately suppresses the old pan");
		require(input.PublishMove(panTablet, heldContact, snap(ContactPhase::Move, hand - 40, 80, time += 4)) &&
			input.PublishMove(Rig::kTouchTablet, contact, snap(ContactPhase::Move, 98, 235, time += 4)),
			"move the suppressed pan and drawing Touch together");
		drawingSample(*touchStroke);
		step();
		require(pan.HasSuppressedContacts() && !pan.Active() && viewIsFixed(),
			"old pan Move cannot move the viewport during the stroke");
		require(input.PublishUp(panTablet, heldContact, snap(ContactPhase::Up, hand - 40, 80, time += 4)),
			"lift the suppressed Touch");
		step();
		require(!pan.HasContacts() && !pan.Active() && viewIsFixed(),
			"old pan terminal recycles without releasing inertia");
		require(input.PublishUp(Rig::kTouchTablet, contact, snap(ContactPhase::Up, 129, 235, time += 4)),
			"lift the drawing Touch");
		drawingSample(*touchStroke);
		auto touchCommit = CommitRuntimeStoredStrokeCpu(*touchStroke, *document, pages, pageIndex, 0,
			StoredStrokeCommitMode::NormalUp, allocate);
		require(touchCommit && viewIsFixed() &&
			settle(renderer, canvas().Strokes()[touchCommit->strokeIndex], fixedView) &&
			pixels(renderer)[235 * size.width + 98] != beforeTouch[235 * size.width + 98],
			"drawing Touch paints at the fixed viewport under the contact");
		input.Recycle(touchStroke->handle);
		require(std::erase(active, touchStroke) == 1 && active.empty(), "retire settled drawing Touch");

		const auto goToSlide = [&](uint32_t index)
		{
			slides.pageIndex = index;
			slides.slideId = slides.slideIds[index];
			++slides.targetRevision;
			CanvasCommand command;
			command.type = Command::SetPresentationTarget;
			command.presentationTarget = std::make_shared<Bridge::PresentationTarget>(slides);
			window.EnqueueCanvasCommand(std::move(command));
			run({});
			require(workspace == Bridge::Workspace::Presentation && pageIndex == index, "switch probe PPT slide");
		};
		goToSlide(0);
		// 离屏探针没有 Host 转交回执，首个空 lane 的回执仍走产品队列。
		const auto laneLoadDeadline = GetTickCount64() + 5000;
		auto laneLoad = pptStore.Take();
		while (!laneLoad && GetTickCount64() < laneLoadDeadline)
		{
			Sleep(1);
			laneLoad = pptStore.Take();
		}
		require(laneLoad && laneLoad->identity.kind == PagedInkRequestKind::LoadLane &&
			laneLoad->result == PagedInkResult::Succeeded && laneLoad->lanePages.empty(), "load the empty probe PPT lane");
		std::optional<PresentationPagedCompletion> receipt{PresentationPagedCompletion{slides.key, std::move(*laneLoad)}};
		require(window.TryEnqueuePresentationCompletion(receipt), "enqueue the probe PPT lane receipt");
		run({});
		append(InkStroke({StoredInkType::Pen, 0x32639a, 0.7f, 0}, {{12, 100, 6}, {38, 100, 6}}));
		targetItem = seed(StoredInkType::Pen, 20, 44);
		markPptMutation();
		const auto pptKey = key();
		const auto pptView = canvas().Viewport();
		const auto pptTiles = CollectVisibleCompositionTiles(runtime().history, pptView, size.width, size.height);
		require(pptTiles.size() == 1, "PPT first-frame probe fits one visible tile");
		CompositionRestoreRequest pptWarm{identity(), pptKey, &canvas(), &runtime().history, pptTiles,
			runtime().history.Items().size(), pptView.x, pptView.y, size.width, size.height};
		require(gpu.PrebuildCompositionTile(pptWarm, pptTiles.front()), "seed a resident node for slide A");
		const auto orderedPptReference = [&]
		{
			const auto view = canvas().Viewport();
			const auto tiles = CollectVisibleCompositionTiles(runtime().history, view, size.width, size.height);
			reference.ClearRTV(reference.layerL2RTV.Get(), kTransparentLayerClearColor);
			CompositionRestoreRequest request{identity(), pptKey, &canvas(), &runtime().history, tiles,
				runtime().history.Items().size(), view.x, view.y, size.width, size.height};
			request.preferOrderedReplay = true;
			require(referenceCache.RestoreComposition(request).path == CompositionRestorePath::OrderedTileReplay,
				"prepare ordered slide reference");
			return pixels(reference);
		};
		goToSlide(1);
		require(pptSlot.pages[0].pendingWrites != 0 && pptSlot.pages[0].residency == PresentationPageResidency::Resident,
			"the warm PPT probe keeps slide A resident until its full-save receipt is consumed");
		require(key() == pptKey && gpu.Residency().hotEntries == 0, "PPT same-lane flip discards only hot tickets");
		append(InkStroke({StoredInkType::Pen, 0xab4422, 0.6f, 0}, {{50, 100, 6}, {120, 100, 6}}));
		const auto beforeWarmFlip = gpu.NextCompositionBuildKey();
		goToSlide(0);
		require(key() == pptKey && firstFrameResidentHits > 0 &&
			gpu.NextCompositionBuildKey() == beforeWarmFlip && readiness.AllReadyFor(pptKey),
			"PPT A to B to A consumes a resident node without a first-frame build");
		const auto withinReadinessTolerance = [](uint32_t actual, uint32_t expected)
		{
			for (int channel = 0; channel < 32; channel += 8)
				if (std::abs(static_cast<int>((actual >> channel) & 0xffu) -
					static_cast<int>((expected >> channel) & 0xffu)) > kCompositionReplayChannelTolerance) return false;
			return true;
		};
		const auto warmed = pixels(renderer);
		const auto ordered = orderedPptReference();
		require(std::equal(warmed.begin(), warmed.end(), ordered.begin(), ordered.end(), withinReadinessTolerance),
			"PPT warm first-frame pixels match ordered replay within readiness tolerance");
		{
			// 视口原点为奇数时，瓦片光栅与整屏逐笔落定的 fwidth 四像素块奇偶不同，笔帽可差到 20 级以上。
			// 回翻后的 L2 已来自瓦片恢复，冷撤回因此与同奇偶的瓦片有序参照比较，不用 expectUndo 的整屏参照。
			const auto state = runtime().rasterState;
			const auto origin = renderer.L2Origin();
			const auto before = pixels(renderer);
			run({Command::Undo});
			require(lastHistoryClass == HistoryOperationClass::Cold && !runtime().history.Find(targetItem)->visible &&
				!gpu.FindHotPreimage(identity(), targetItem, key(), state) &&
				renderer.L2Origin().x == origin.x && renderer.L2Origin().y == origin.y,
				"PPT cold undo after the warm flip commits history and preserves the origin");
			const auto after = pixels(renderer);
			const auto written = dirty.Rects();
			for (size_t i = 0; i < after.size(); ++i)
			{
				if (after[i] == before[i]) continue;
				const POINT point{ static_cast<LONG>(i % size.width), static_cast<LONG>(i / size.width) };
				require(std::any_of(written.begin(), written.end(), [&](const RECT& rect) { return PtInRect(&rect, point); }),
					"PPT cold undo dirty covers every changed pixel");
			}
			fill(gpu, readiness);
			const auto undone = pixels(renderer);
			const auto orderedUndone = orderedPptReference();
			require(std::equal(undone.begin(), undone.end(), orderedUndone.begin(), orderedUndone.end(), withinReadinessTolerance),
				"PPT cold undo after the warm flip matches ordered tile replay within readiness tolerance");
		}

		const auto beforeColdFlip = gpu.NextCompositionBuildKey();
		goToSlide(1);
		require(firstFrameResidentHits == 0 && gpu.NextCompositionBuildKey() == beforeColdFlip &&
			readiness.AllReadyFor(pptKey) && pixels(renderer) == orderedPptReference(),
			"nonempty cold slide keeps ordered pixels and does not build nodes in the first frame");
		run({Command::Undo}); // B 已空，A 的旧节点仍驻留，Resize 后可直接检查空页释放。
		require(!pan.Active() && gpu.Residency().compositionPages > 0, "seed stale pages for a static Resize");
		require(renderer.Resize(nullptr, size.width + 1, size.height), "resize the offscreen renderer without pan");
		window.CommitSize(size.width + 1, size.height);
		resizeRaster();
		require(key() != pptKey && readiness.AllReadyFor(key()), "static Resize redraws the visible L2 first");
		// 分页存储异步完成时会向输入队列投递控制唤醒，离屏探针没有主循环替它确认，回收会一直按待处理输入让出。
		// 每次服务前先确认这些唤醒，不出队任何触点。
		const auto acknowledgeStorageWakes = [&]
		{
			ContactRecord* record = nullptr;
			while (input.TryDequeue(record) && !record) input.AcknowledgeControlWake();
			require(!record, "no contact is pending during static Resize maintenance");
		};
		acknowledgeStorageWakes();
		require(serviceAtRest(), "static Resize schedules stale-raster eviction without a pan");
		for (int step = 0; step < 32; ++step)
		{
			acknowledgeStorageWakes();
			if (!serviceAtRest()) break;
		}
		require(gpu.Residency().residentNodes == 0 && gpu.Residency().compositionPages == 0,
			"static Resize evicts stale nodes and releases their empty pages");
		finished = true;
	}
};
#if INKEYS_TESTING
static thread_local PanHistoryCommandTest* panHistoryCommandTest = nullptr;
#else
static constexpr PanHistoryCommandTest* panHistoryCommandTest = nullptr; // 发布版恒为空，绘制循环里的测试分支整段去掉
#endif

static void CheckOffscreenPanHistoryCommands(InkRenderer& renderer, InkRenderer& reference, int width, int height,
	std::function<std::vector<uint32_t>(InkRenderer&)> pixels)
{
	// 与 Host 生命周期相同，先析构控制器等待分页服务，再移除本次测试的私有文件。
	struct Storage
	{
		std::filesystem::path path = std::filesystem::temp_directory_path() / (L"Inkeys-PanHistory-" +
			std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
		Storage()
		{
			if (!std::filesystem::create_directory(path)) throw std::runtime_error("history probe needs a fresh storage directory");
		}
		~Storage() { std::error_code error; std::filesystem::remove_all(path, error); }
	} storage;
	Bridge::PresentationTarget slides;
	slides.key.bytes[0] = 0xC2;
	slides.bindingMode = Bridge::SlideBindingMode::StableSlideId;
	slides.sourceIdentity = slides.presentationName = "pan-history.pptx";
	slides.slideIds = {101, 102};
	slides.totalPages = 2;
	slides.bindingRevision = slides.sessionRevision = 1;
	PagedInkStoreOptions pptOptions;
	pptOptions.root = storage.path.wstring();
	pptOptions.naming = {PagedInkFileKind::Presentation,
		std::wstring(slides.presentationName.begin(), slides.presentationName.end()), draw3::uink::UInkGuid(slides.key.bytes)};
	pptOptions.pageContext.workspaceGuid = PptTestGuid(0xC3);
	pptOptions.pageContext.workspaceType = 2;
	pptOptions.hostId = FormatPresentationKey(slides.key);
	PagedInkStore pptStore(std::move(pptOptions));
	auto input = std::make_unique<ContactInputCoordinator>();
	auto window = std::make_unique<WindowController>();
	window->CommitSize(width, height);
	auto sessions = std::make_shared<TargetPresentationSessions>();
	DrawingControllerRuntimeObserver observer;
	observer.context = &pptStore;
	observer.presentationStoreRequested = [](void* context, const Bridge::PresentationTarget&) noexcept
	{
		return static_cast<PagedInkStore*>(context);
	};
	observer.whiteboardRoot = storage.path.wstring();
	DrawingController controller(*input, *window, renderer, sessions, CreateStrokeModelConfiguration(96), observer);
	controller.SetLaserParticleOptions(0);
	controller.SetInterruptedStrokeReconnectEnabled(false);
	CanvasPanInertiaOptions inertia;
	inertia.mouse = true;
	controller.SetCanvasPanInertiaOptions(inertia);
	PanHistoryCommandTest script{reference, std::move(pixels), std::move(slides), pptStore};
#if INKEYS_TESTING
	struct ResetProbe { ~ResetProbe() { panHistoryCommandTest = nullptr; } } reset;
	panHistoryCommandTest = &script;
#endif
	controller.Run();
	if (!script.finished) throw std::runtime_error("offscreen history controller did not reach the command consumer");
}
