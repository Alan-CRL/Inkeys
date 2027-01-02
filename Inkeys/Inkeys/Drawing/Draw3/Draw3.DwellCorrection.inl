// 停留纠正：在 DrawingController::Run 内引入（紧跟后台识别的提案服务），所有状态都只在绘制线程读写。
// 流程：每帧检查各接触的停留 → 把笔仍按着的这一笔交给停留识别线程 → 取回结果并校验 → 就地把手绘换成直线或形状。
// 直线：起点固定、终点跟笔（带预测），与形状工具画直线同一条路径；形状：笔尖命中可抓的点就以编辑会话拖它，否则定住。
// 抬笔后按形状工具的提交路径入库（一条历史）并进入形状编辑。
struct DwellInFlight
{
	std::uint64_t jobId = 0;
	RuntimeStroke* runtime = nullptr;
	ContactRecord* record = nullptr;
	std::uint64_t generation = 0;
	std::uint64_t epoch = 0;
	DrawingTool tool = DrawingTool::Pen;
	InkViewport viewport = {};
	int64_t submitQpc = 0;
	bool cancelRequested = false;
};
std::optional<DwellInFlight> dwellInFlight;
std::uint64_t dwellJobCounter = 0;

// 由活动笔画构造停留识别任务：点列与运动样本加上落笔时锁存的视口，与入库笔画同一画布坐标；
// 窗口里更早的几笔（同一页、同一场景）只作直线判定的书写语境。
auto buildDwellJob = [&](RuntimeStroke& runtime, int64_t nowQpc) -> std::optional<RecognitionJob>
{
	try
	{
		const std::optional<StoredInkStyle> style = StoredStyleForTool(runtime.tool, runtime.visualStyle);
		// 纠正可读取试算尾段，不提前提交到正式笔迹。
		const auto& preview = runtime.stroke.settlingPreview;
		const size_t pointCount = runtime.stroke.realPoints.size() + preview.points.size();
		if (!style || pointCount < 2) return std::nullopt;
		float holdX = 0.0f, holdY = 0.0f;
		if (!runtime.dwell.HoldPoint(holdX, holdY)) return std::nullopt;
		const float viewportX = runtime.viewport.x, viewportY = runtime.viewport.y;
		auto record = std::make_shared<RecognitionStroke>();
		record->pageGuid = runtime.ownerPageGuid;
		record->sceneGeneration = acceptedStrokeSceneGeneration;
		record->style = *style;
		record->points.reserve(pointCount);
		for (const auto* points : { &runtime.stroke.realPoints, &runtime.stroke.settlingPreview.points })
			for (const InkPoint& point : *points)
				record->points.push_back({ point.x + viewportX, point.y + viewportY, point.r * 2.0f });
		record->nominalWidth = runtime.stroke.widthEstimator.baseDiameter;
		record->hasProvenance = true;
		record->scale = CaptureShapeRecognitionScale(runtime.speedEraserDisplayScale, runtime.handle.record->DownSnapshot().source);
		record->deviceMode = runtime.speedEraserDeviceMode == SpeedEraser::DeviceMode::LargeScreen
			? CV::ShapeDeviceMode::LargeTouch : CV::ShapeDeviceMode::Desktop;
		const SpeedEraser::DisplayScale& display = runtime.speedEraserDisplayScale;
		if (display.pixelWidth > 0 && display.pixelHeight > 0 && std::isfinite(display.dipPerPixelX) &&
			std::isfinite(display.dipPerPixelY) && display.dipPerPixelX > 0 && display.dipPerPixelY > 0)
			record->screenShortSideDip = (std::min)(static_cast<float>(display.pixelWidth) * display.dipPerPixelX,
				static_cast<float>(display.pixelHeight) * display.dipPerPixelY);
		const ActiveStroke& motionStroke = runtime.stroke;
		if (motionStroke.motionCaptureEnabled)
		{
			RecognitionMotionBlock& motion = record->motion;
			motion.captured = true;
			motion.truncated = motionStroke.motionCaptureTruncated || preview.motionTruncated;
			motion.qpcOrigin = runtime.qpcOrigin;
			motion.qpcFrequency = qpcFrequency;
			motion.viewportX = viewportX;
			motion.viewportY = viewportY;
			motion.modeled.reserve(motionStroke.motionCapture.size());
			for (const MotionCaptureSample& sample : motionStroke.motionCapture)
				motion.modeled.push_back({ sample.x + viewportX, sample.y + viewportY,
					sample.velocityX, sample.velocityY, sample.accelerationX, sample.accelerationY,
					sample.modelTime, sample.timeOffset, static_cast<std::uint8_t>(sample.phase), sample.segment });
			for (const auto& sample : preview.motion)
			{
				if (motion.modeled.size() >= kMotionCaptureLimit) { motion.truncated = true; break; }
				motion.modeled.push_back({ sample.position.x + viewportX, sample.position.y + viewportY,
					sample.velocity.x, sample.velocity.y, sample.acceleration.x, sample.acceleration.y,
					sample.time.Value(), static_cast<float>(motionStroke.modelTimeOffset),
					static_cast<std::uint8_t>(MotionCapturePhase::Settle), motionStroke.motionCaptureSegment });
			}
			motion.input.reserve(motionStroke.inputCapture.size());
			for (const InputCaptureSample& sample : motionStroke.inputCapture)
				motion.input.push_back({ sample.x + viewportX, sample.y + viewportY, sample.qpc,
					static_cast<std::uint8_t>(sample.phase), sample.synthetic, sample.segment });
		}
		record->commitQpc = nowQpc;
		record->hapticCursorId = strokeHapticCursor(runtime);
		if (!FinalizeRecognitionStrokeBounds(*record)) return std::nullopt;
		RecognitionJob job;
		job.id = ++dwellJobCounter;
		job.priority = RecognitionPriority::Standard;
		// 停留纠正与“直线拉直”“形状纠正”两个开关完全独立：两类都判定。
		job.switches = 3u;
		job.reRecognition = false;
		job.dwell = true;
		job.holdPoint = { holdX + viewportX, holdY + viewportY, 0.0f };
		job.issueQpc = nowQpc;
		// 只取仍在历史里可见的笔：撤回、擦除隐藏或被纠正代表的原稿不再算书写语境。
		const CanvasRuntimeHistory* history = runtime.ownerPageIndex < pageRuntimeStates.size()
			? &pageRuntimeStates[runtime.ownerPageIndex].history : nullptr;
		for (const RecognitionStrokeRef& previous : dwellContextRecords)
		{
			if (!previous || !history || previous->pageGuid != record->pageGuid || previous->sceneGeneration != record->sceneGeneration)
				continue;
			const RenderItemState* item = history->Find(previous->item);
			if (!item || !item->active || !item->visible) continue;
			job.entries.push_back({ previous, {}, 0, 0, 0, 0 });
		}
		job.entries.push_back({ std::move(record), {}, 0, 0, 0, nowQpc });
		return job;
	}
	catch (...)
	{
		return std::nullopt;
	}
};

// 就地转换：成功返回空，失败返回原因（笔迹保持手绘）。
auto applyDwellConversion = [&](RuntimeStroke& runtime, const RecognitionProposal& proposal, const char*& mode) -> const char*
{
	const std::optional<draw3::shapes::ShapeObject>& recognized = proposal.result->replacement.Shape();
	if (!recognized) return "no_shape";
	draw3::shapes::ShapeObject object = *recognized;
	// 识别在画布坐标里构造；活动形状在目标坐标里，提交时再加回视口（FinalizeRuntimeShape）。
	object.transform.dx -= runtime.viewport.x;
	object.transform.dy -= runtime.viewport.y;
	InkGuid identity;
	if (!TryCreateInkGuid(identity)) return "guid";
	object.id = identity.Bytes();
	object.revision = 1;
	const float displayScale = presentation_.SceneTarget().transform.dpiScale;
	const draw3::shapes::Vec2 pen{ runtime.lastInputSnapshot.position.x, runtime.lastInputSnapshot.position.y };
	RuntimeShapeState next;
	next.generic = true;
	next.id = object.id;
	next.style = object.style;
	next.revision = object.revision;
	next.rawEndpoint = { pen.x, pen.y };
	next.active = true;
	next.visualChanged = true;
	if (proposal.kind == RecognitionProposalKind::Line)
	{
		// 直线：起点取识别结果的起点，终点此后跟随笔尖（与形状工具画直线同一路径，带预测）。
		std::optional<draw3::shapes::Vec2> start;
		for (const draw3::shapes::EditHandle& handle : draw3::shapes::BuildEditHandles(object, { displayScale, 0.25f }))
			if (handle.id == draw3::shapes::EditHandleId::VertexBase) start = handle.position;
		if (!start) return "line_start";
		next.tool = { draw3::shapes::PresetKind::Line, draw3::shapes::CreationMode::Drag };
		next.primitive.start = { start->x, start->y, 0.0f, 0.0f };
		next.primitive.end = next.primitive.start;
		if (!SetShapeVisualEndpoint(next, next.rawEndpoint) || !next.object) return "line_build";
		mode = "line";
	}
	else
	{
		if (!draw3::shapes::BuildRenderData(object, next.renderData)) return "render_data";
		next.object = object;
		next.dwellBase = object;
		next.primitive.start = next.primitive.end = { pen.x, pen.y, 0.0f, 0.0f };
		constexpr float kHandleHitDip = 22.0f; // 与形状编辑抓控制点同一命中半径
		const std::optional<DwellGrab> grab = ResolveDwellGrab(object, pen, kHandleHitDip * displayScale, displayScale);
		draw3::shapes::EditSession session;
		if (grab && session.Begin(object, grab->handleId, grab->map.Apply(pen), { displayScale, 0.25f }))
		{
			next.dwellEdit = std::move(session);
			next.dwellMap = grab->map;
			mode = "grab";
		}
		else
		{
			// 未命中：视同此刻抬笔，形状定住，笔再移动不画任何东西，真正抬笔后进入编辑。
			next.dwellFixed = true;
			mode = "fixed";
		}
	}
	// 换入：手绘的稳定前缀与尾段不再属于这一笔，重建共享活动层（与手掌转换同一路径），其余接触与 L2 保留。
	RECT oldDirty = runtime.visibleDirty;
	UnionRectInPlace(oldDirty, runtime.stroke.currentL0Rect);
	UnionRectInPlace(oldDirty, runtime.stroke.lastL0Rect);
	UnionRectInPlace(pendingPalmDirty, oldDirty);
	palmLayersNeedRebuild = true;
	runtime.stroke.l1WriteRegion.Clear();
	runtime.stroke.l1WriteRegionKnown = true;
	runtime.stroke.predictedResults.clear();
	ResolvePenSettlingPreview(runtime.stroke, { next.rawEndpoint.x, next.rawEndpoint.y },
		runtime.stroke.logicalInputTime, true, runtime.lastModelInputTime);
	LeavePenModelClock(runtime);
	runtime.shape = std::move(next);
	ExtractShapeModeledEndpoint(runtime);
	runtime.dwellEligible = false;
	// 已是形状：不再参与手掌晋升。
	if (!runtime.palm.active) { runtime.palm.eligible = false; runtime.palm.locked = true; }
	return nullptr;
};

auto serviceDwellCorrection = [&]()
{
	if (!dwellWorker) return;
	const bool enabled = window_.DwellCorrectionEnabled();
	const auto findRuntime = [&](const DwellInFlight& flight) -> RuntimeStroke*
	{
		for (RuntimeStroke* runtime : active)
			if (runtime == flight.runtime && runtime->handle.record == flight.record && runtime->handle.generation == flight.generation)
				return runtime;
		return nullptr;
	};
	dwellWake.ready.store(false, std::memory_order_release);
	while (std::optional<RecognitionJobResult> result = dwellWorker->TakeResult())
	{
		if (!dwellInFlight || result->jobId != dwellInFlight->jobId) continue;
		const DwellInFlight flight = *dwellInFlight;
		dwellInFlight.reset();
		const int64_t now = recognitionQpc();
		if (result->outcome != RecognitionJobOutcome::Proposal || !result->proposal || !result->proposal->result)
		{
			if (ShapeRecognitionDiagnosticsEnabled())
				DiagnosticOutput::Line(recognitionLog) << "[ShapeRecognition] dwell_result job=" << flight.jobId << " outcome=" <<
					(result->outcome == RecognitionJobOutcome::Cancelled ? "cancelled" :
						result->outcome == RecognitionJobOutcome::Failed ? "failed" : "none") <<
					" wait_us=" << recognitionMicroseconds(flight.submitQpc, now) << std::endl;
			continue;
		}
		RuntimeStroke* runtime = findRuntime(flight);
		// 校验：同一接触仍按着、仍在这次停留里（没离开停留范围）、开关开着、工具与视口没变、没有图形编辑焦点。
		// 已请求取消的任务一律丢弃：识别线程可能在取消前已算完，开关随后又被打开时不能再生效。
		const char* reason = flight.cancelRequested ? "cancelled" : !enabled ? "disabled" : !runtime ? "contact_gone" :
			runtime->ended || runtime->cancelled || runtime->awaitingReconnect ? "lifted" :
			runtime->dwell.Epoch() != flight.epoch ? "moved_away" : runtime->shape.active ? "already_shape" :
			runtime->tool != flight.tool ? "tool_changed" : runtime->palm.active || runtime->palmObservationOnly ? "palm" :
			runtime->viewport.x != flight.viewport.x || runtime->viewport.y != flight.viewport.y ? "viewport_changed" :
			shapeUi.focus.Active() ? "focus" : nullptr;
		const char* mode = "none";
		if (!reason) reason = applyDwellConversion(*runtime, *result->proposal, mode);
		if (ShapeRecognitionDiagnosticsEnabled())
			DiagnosticOutput::Line(recognitionLog) << "[ShapeRecognition] " << (reason ? "dwell_discard" : "dwell_apply") << " job=" << flight.jobId << " kind=" <<
				(result->proposal->kind == RecognitionProposalKind::Line ? "line" : "shape") <<
				" type=" << CV::ShapeTypeName(result->proposal->result->type) << " mode=" << mode <<
				" reason=" << (reason ? reason : "none") <<
				" wait_us=" << recognitionMicroseconds(flight.submitQpc, now) << std::endl;
		if (!reason) recordRecognitionCompute(*result->proposal); // 笔还按着，没有抬笔延迟
		if (!reason) playCorrectionHaptic(strokeHapticCursor(*runtime), true, "dwell");
	}
	// 在途任务的那一笔已经无效：取消，尽快腾出线程。
	if (dwellInFlight && !dwellInFlight->cancelRequested)
	{
		RuntimeStroke* runtime = findRuntime(*dwellInFlight);
		if (!enabled || !runtime || runtime->ended || runtime->cancelled || runtime->dwell.Epoch() != dwellInFlight->epoch)
		{
			dwellWorker->CancelJob(dwellInFlight->jobId);
			dwellInFlight->cancelRequested = true;
		}
	}
	if (dwellInFlight || !enabled || !dwellWorker->Running()) return;
	const int64_t now = recognitionQpc();
	for (RuntimeStroke* runtime : active)
	{
		if (!runtime || !runtime->dwellEligible || runtime->ended || runtime->cancelled || runtime->awaitingReconnect ||
			runtime->shape.active || runtime->palmObservationOnly || runtime->palm.active ||
			(runtime->tool != DrawingTool::Pen && runtime->tool != DrawingTool::HardPen)) continue;
		const double seconds = QpcDeltaSeconds(now, runtime->qpcOrigin, qpcFrequency);
		if (!runtime->dwell.Poll(seconds)) continue;
		std::optional<RecognitionJob> job = buildDwellJob(*runtime, now);
		if (ShapeRecognitionDiagnosticsEnabled())
			DiagnosticOutput::Line(recognitionLog) << "[ShapeRecognition] dwell_trigger job=" << (job ? job->id : 0) << " device=" << Dwell::DeviceClassName(runtime->dwellDevice) <<
				" diameter_px=" << runtime->dwell.Diameter() << " path_px=" << runtime->dwell.PathLength() <<
				" hold_ms=" << runtime->dwell.HoldSeconds(seconds) * 1000.0 << " points=" << runtime->stroke.realPoints.size() <<
				" context=" << (job ? job->entries.size() - 1 : 0) << std::endl;
		if (!job) continue;
		DwellInFlight flight{ job->id, runtime, runtime->handle.record, runtime->handle.generation, runtime->dwell.Epoch(),
			runtime->tool, runtime->viewport, now, false };
		if (dwellWorker->SubmitJob(std::move(*job))) dwellInFlight = flight;
		break; // 一次只算一笔
	}
};
