// 仅离屏自检在当前线程安装此脚本；通过真实命令队列同步观察命令帧的 L2。
struct PanHistoryCommandTest
{
	InkRenderer& reference;
	std::function<std::vector<uint32_t>(InkRenderer&)> pixels;
	bool finished = false;

	void Exercise(InkRenderer& renderer, WindowController& window, ContactInputCoordinator& input,
		CanvasPanInput& pan, std::optional<InkCanvasCollection>& document, size_t& pageIndex, std::vector<CanvasPageRuntimeState>& pages,
		InkHistoryGpuCache& gpu, TileReadiness& readiness, const std::function<InkHistoryRasterKey()>& key,
		const std::function<bool(std::span<const SignedTileCoordinate>, size_t, RECT&)>& ensure,
		ShapeUiRuntime& shapes,
		std::vector<BakedLaserStroke>& lasers, LaserTrailLifecycle& laserLife, const Bridge::Workspace& workspace,
		const std::function<InkRasterStateToken()>& allocate, const std::function<void(DirtyRegion&)>& consume,
		const std::function<RuntimeStroke*(ContactRecord*)>& penDown, const std::function<void(RuntimeStroke&)>& penSample)
	{
		const auto require = [](bool ok, const char* what) { if (!ok) throw std::runtime_error(what); };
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
		uint32_t contact = 0;
		CanvasPanInertiaOptions options; options.mouse = true;
		pan.SetInertiaOptions(options);
		pan.ObserveDisplay({});
		const auto step = [&]
		{
			const auto sample = pan.Step(input, Rig::Qpc(time), Rig::kFrequency, false,
				{static_cast<float>(size.width), static_cast<float>(size.height)});
			pan.ApplyToCanvas(canvas(), sample.contentDeltaPixels, [&](InkViewport next)
			{
				return RefreshViewportL2(renderer, gpu, readiness, key(), &canvas(), &runtime().history, next, size.width,
					size.height, ViewportRefreshMode::PanShift) != L2ViewportUpdate::Unchanged;
			});
		};
		const auto advance = [&]
		{
			time += 8;
			if (pan.Phase() == CanvasPanPhase::Locked)
			{
				hand -= 4;
				require(input.PublishMove(Rig::kMouseTablet, contact, Rig::Snap(ContactPhase::Move, hand, 80, time)),
					"publish held drag movement");
			}
			step();
		};
		const auto release = [&]
		{
			time += 1;
			require(input.PublishUp(Rig::kMouseTablet, contact, Rig::Snap(ContactPhase::Up, hand, 80, time)),
				"publish terminal pan contact");
			step();
		};
		const auto start = [&](bool coast)
		{
			time += 100;
			hand = 220;
			ContactRecord* record = nullptr;
			require(input.PublishDown(Rig::kMouseTablet, ++contact, InputDeviceType::MouseLeft,
				Rig::Snap(ContactPhase::Down, hand, 80, time)), "seed mouse pan");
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
			pan.ForgetExactViewport();
			start(coast);
			// 平移后新窗口同时含部分有效块和完全缺失块，两者都在最后一笔足迹内。
			fill(gpu, readiness);
			const auto old = canvas().Viewport();
			const InkViewport next{old.x + 270, old.y - 11, 1};
			// 提前按目标视口的键存入旧画面，使热前像可命中；真正撤回时仍为非零原点。
			const auto hot = gpu.CapturePreimage({identity(), ink, key(), runtime().beforeStates[ink.index],
				runtime().rasterState, runtime().history.Find(ink)->undoTiles, next.x, next.y, size.width, size.height});
			require(hot.status == HotPreimageCaptureStatus::Captured && gpu.CommitPreimage(hot.ticket),
				"seed observable hot preimage");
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
				const bool seedHot = cmd == Command::Undo && cursor == 5;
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
				require(gpu.Residency().hotEntries == (seedHot ? 1u : 0u), "moving history must not consume or capture hot preimages");
				if (seedHot) gpu.DiscardHotPreimages();
				require(after != before, "history test operation must visibly change L2");
				const auto rects = dirty.Rects();
				const auto& nextTiles = runtime().history.Find(id)->compositionTiles;
				affected.insert(affected.end(), nextTiles.begin(), nextTiles.end());
				std::sort(affected.begin(), affected.end());
				affected.erase(std::unique(affected.begin(), affected.end()), affected.end());
				const auto world = L2WorldViewport(canvas().Viewport(), size.width, size.height);
				for (const auto tile : affected)
				{
					const RECT domain = L2ScreenRect(VisibleL2Tile(tile, world), world);
					for (LONG y = domain.top; y < domain.bottom; ++y)
						for (LONG x = domain.left; x < domain.right; ++x)
							require(std::any_of(rects.begin(), rects.end(), [&](const RECT& r) { return PtInRect(&r, {x, y}); }),
								"whole clipped history tile must be dirty");
				}
				compare();
				RECT ignored{};
				require(!RestoreMissingTile(readiness, queued, queuedTile, staleHistory.Items().size(), ignored, true) &&
					pixels(renderer) == after, "queued pre-command strip may not overwrite the undo");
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
		switchWorkspace(Bridge::Workspace::Desktop);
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
		const auto rolledBack = pixels(renderer);
		std::vector<uint8_t> affectedPixels(rolledBack.size());
		const auto world = L2WorldViewport(canvas().Viewport(), size.width, size.height);
		for (auto tile : runtime().history.Find(target)->compositionTiles)
		{
			const RECT rect = L2ScreenRect(VisibleL2Tile(tile, world), world);
			if (IsEmptyRect(rect)) continue;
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
		compare(); // 在独立设备建立正常布局的同一底图，再沿同一抬笔路径叠画。
		const auto beforePen = pixels(renderer);
		window.SetSelectionMode(false);
		window.SetActiveTool(DrawingTool::Pen);
		require(input.PublishDown(Rig::kPenTablet, ++contact, InputDeviceType::Pen,
			Rig::Snap(ContactPhase::Down, 75, 235, ++time)), "publish drawing pen during inertia");
		ContactRecord* record = nullptr;
		while (input.TryDequeue(record) && !record) input.AcknowledgeControlWake();
		auto* stroke = record ? penDown(record) : nullptr;
		require(stroke && stroke->tool == DrawingTool::Pen && !pan.Active() &&
			renderer.L2Origin().x == 0 && renderer.L2Origin().y == 0 && pixels(renderer) == beforePen,
			"accepted pen stops motion and preserves normal pixels before writing");
		require(input.PublishMove(Rig::kPenTablet, contact, Rig::Snap(ContactPhase::Move, 98, 235, time += 8)), "move drawing pen");
		penSample(*stroke);
		require(input.PublishUp(Rig::kPenTablet, contact, Rig::Snap(ContactPhase::Up, 129, 235, time += 8)), "lift drawing pen");
		penSample(*stroke);
		require(stroke->ended && !stroke->cancelled, "controller consumed real pen terminal");
		auto commit = CommitRuntimeStoredStrokeCpu(*stroke, *document, pages, pageIndex, 0, StoredStrokeCommitMode::NormalUp, allocate);
		require(commit.has_value(), "commit first settled stroke after inertia");
		const auto viewport = canvas().Viewport();
		const auto settle = [&](InkRenderer& targetRenderer)
		{
			targetRenderer.ClearOperatorLayer(targetRenderer.layerL0);
			HighlighterGeometry highlighter;
			std::vector<InkPoint> points;
			const auto raster = DrawStoredStroke(canvas().Strokes()[commit->strokeIndex], targetRenderer,
				{&targetRenderer.layerL0, viewport.x, viewport.y, size.width, size.height}, points, highlighter);
			require(raster.succeeded && !IsEmptyRect(raster.dirty) &&
				targetRenderer.ApplyOperatorLayer(targetRenderer.layerL2RTV.Get(), targetRenderer.layerL0, raster.dirty),
				"resolve first settled stroke");
		};
		settle(reference);
		settle(renderer);
		const auto afterPen = pixels(renderer);
		require(afterPen != beforePen && afterPen[235 * size.width + 98] != beforePen[235 * size.width + 98],
			"first settled stroke changes pixels under the pen");
		require(afterPen == pixels(reference), "first settled stroke differs from normal-layout reference");
		input.Recycle(stroke->handle);
		finished = true;
	}
};
static thread_local PanHistoryCommandTest* panHistoryCommandTest = nullptr;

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
	auto input = std::make_unique<ContactInputCoordinator>();
	auto window = std::make_unique<WindowController>();
	window->CommitSize(width, height);
	TransparentPresentationController presentation;
	DrawingControllerRuntimeObserver observer;
	observer.whiteboardRoot = storage.path.wstring();
	DrawingController controller(*input, *window, renderer, presentation, CreateStrokeModelConfiguration(96), observer);
	controller.SetLaserParticleOptions(0);
	controller.SetInterruptedStrokeReconnectEnabled(false);
	PanHistoryCommandTest script{reference, std::move(pixels)};
	struct ResetProbe { ~ResetProbe() { panHistoryCommandTest = nullptr; } } reset;
	panHistoryCommandTest = &script;
	controller.Run();
	if (!script.finished) throw std::runtime_error("offscreen history controller did not reach the command consumer");
}
