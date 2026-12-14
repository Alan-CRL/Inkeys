// 绘制线程触觉仲裁器（E 任务）。
// E1：从 DrawingController 原样搬出（单一所有者，G1）。E2a：Click 播放归属、待发队列、保护窗口与服务时点（白名单 W1–W6，
// 转移表见 .trellis/tasks/12-10-haptic-e-arbiter-refactor/research/e2a-transition-table.md §2、§6；§6 优先）。
// E2b：悬停层屏蔽（白名单 W7–W8，research/e2b-hover-layer.md）：笔悬停于控件时不预设书写波形，Pen 被控件认领时停止预设。
// 由 Draw3.DrawingController.cpp 在 DrawingController 成员定义之前包含（同一模块单元，可见 IHapticBackend、DrawingTool 与匿名命名空间工具函数）。
// 单一所有者（G1）：只有本类持有触觉后端并执行 Attach / Detach / Stop / Tick / Click；DrawingController 不再持有后端。
// 外部状态一律经 IHapticEnvironment 在原位置读取，不预先拍成值快照（design §4）。

// 仲裁器读取的全部绘制线程状态；DrawingController::Run 内的适配器逐字承接原表达式（G4）。
class IHapticEnvironment
{
public:
	virtual ~IHapticEnvironment() = default;
	virtual bool DrawingHapticsEnabled() = 0;
	virtual std::uint64_t PointerRevision() = 0;
	// 触觉段的连续反馈门禁（原 `continuousAllowed`）。
	virtual bool FrameContinuousAllowed() = 0;
	// canvasHapticsAvailable 的门禁部分（原 lambda 中 Pan / 抑制取窗口状态的那组）。
	virtual bool CanvasGateOpen() = 0;
	virtual bool TakePointerLeave() = 0;
	virtual std::int64_t PointerLeaveQpc() = 0; // 最近一次清除范围的 QPC 时刻（E2b）
	virtual bool TakePointer(Haptics::CanvasPointerRequest& pointer) = 0;
	virtual void ResetPointer() = 0;
	virtual DrawingTool ActiveTool() = 0;
	virtual unsigned PenContacts() = 0;
	// 活动笔划逐项读取：与原循环中对 RuntimeStroke 字段的读取一一对应，只在原守卫通过后才读后续字段。
	virtual std::size_t ActiveCount() = 0;
	// 原 `!runtime || runtime->metricDeviceType != InputDeviceType::Pen || runtime->ended || runtime->awaitingReconnect`
	virtual bool ActiveStrokeSkipped(std::size_t index) = 0;
	virtual const SpeedEraser::InputSource& ActiveStrokeSource(std::size_t index) = 0; // runtime->lastInputSnapshot.source
	virtual bool ActiveStrokeEligible(std::size_t index) = 0;                          // runtime->hapticEligible
	virtual HapticContinuousFeedback ActiveStrokeFeedback(std::size_t index) = 0;      // HapticFeedbackForRuntime(*runtime)
	// 存在未结束（含续接等待）的合格笔划（hapticEligible 授予 Pen 设备的笔划，含 Laser）。
	virtual bool UnfinishedEligiblePen() = 0;
	// Click 门禁（W4）：未结束的合格笔划、Pan 持有接触、隔离接触期间不播放，待发 Click 保留至期限。
	virtual bool ClickGateClosed() = 0;
	virtual void LogCanvasPointer(const Haptics::CanvasPointerRequest& pointer, bool continuousAllowed) = 0;
	// 悬停层（E2b，design §5.2、§10.3）：可信悬停样本、上层提交键（各层已提交代际与可见性）、只读层命中（控件或撤下拦截为 true）。
	virtual bool TrustedHoverSample(DrawingCursorSample& sample) = 0;
	// 下一次可信样本发布时唤醒绘制线程一次；seenSequence 为本段读到的样本序号（期间已有新样本则立即唤醒）。
	virtual void WantFreshHoverSample(std::uint64_t seenSequence) = 0;
	virtual std::uint64_t UpperLayerKey() = 0;
	virtual bool HoverHitsControl(float x, float y) = 0;
	// 门禁关闭时的范围重置（保留悬停范围为补登记候选），与门禁恢复时的补登记（候选须属当前绘制目标窗口，返回是否重建）。
	virtual void ResetPointerForGate() = 0;
	virtual int RearmPointer() = 0; // 1 已重建；0 无候选或已丢弃；-1 接触未结束，稍后再试
	// 形状编辑层持有的、按在画布控制点 / 主体上的笔接触的 tablet cursor；无为 0（实机 12-12）。
	virtual std::uint32_t ShapeDragCursor() = 0;
};

class HapticArbiter
{
public:
	enum class HoverLayer : std::uint8_t { Unknown, Canvas, Control }; // 悬停层（E2b）；Unknown 视同 Canvas
	// 发送成功起的保护窗口（含 250 ms 当刻，与 ClickSource::Current 的边界一致）：窗口内画布侧不对后端发命令（W1），到期解绑（W6）。
	static constexpr std::uint64_t ClickProtectMs = 250;
	// 待发队列上限与邮箱槽数相同（design §10.2）。
	static constexpr std::size_t MaxPendingClicks = 8;
	// 识别纠正 Click 之后暂停连续波形的时长（同 feature/recognition 原值）。
	static constexpr std::uint64_t CorrectionHoldMs = 60;

	HapticArbiter(IHapticBackend* backend, Haptics::ClickMailbox* clicks) noexcept : backend_(backend), clicks_(clicks) {}

	void SetTrace(Haptics::ITraceSink* trace) noexcept { trace_ = trace; }
	bool Available() const noexcept { return backend_ != nullptr; }
	bool CanvasBound() const noexcept { return canvasBound_; } // 仅诊断日志读取

	// 构造期（B1）：按配置启停后端。后端停用时同时解除绑定（同 PenHapticFeedback::SetEnabled）。
	void Configure(bool enabled) noexcept
	{
		HAPTIC_TRACE_SITE(1);
		if (backend_) backend_->SetEnabled(enabled);
		if (!enabled) { attached_ = 0; presetActive_ = presetWithheld_ = false; }
	}

	// Run 开头：与原 Run 局部变量的初值一致。
	void OnRunStart(bool drawingHapticsEnabled) noexcept
	{
		RegisterOwner();
		canvasBound_ = false;
		previousDrawingHapticsEnabled_ = drawingHapticsEnabled;
		previousContinuousAllowed_ = true;
		rearmPending_ = false;
		shapeDragPlaying_ = false;
		correctionHoldUntil_ = 0;
		canvasRevision_ = 0;
		canvasPointer_ = {};
		presetTool_ = DrawingTool::Pen;
		ClearClickState();
		ClearHoverState();
	}

	// M4 之后（B2）：画布接触开始，未匹配即解绑。保护窗口内无论是否匹配都不发命令、不清 Click 归属（W1，转移表 #8、§6.8）。
	void OnCanvasContactBegin(bool matched) noexcept
	{
		CheckOwner();
		if (!matched) deferredRange_.reset();
		if (Protected(Now()))
		{
			canvasBound_ = false;
			return;
		}
		// 已到期、尚未经 #2 处理的 Click 在此只清归属（同 E1；离散波形已播完）。已硬撤销的 Click 若是匹配 Begin 则保留归属，
		// 交下一段 #1 解绑：重排的范围请求可能在 B9 之前被窗口线程清掉，不能依赖 B9 停止它。未匹配分支本身即解绑。
		HAPTIC_TRACE_SITE(2);
		if (!matched) { Detach(); canvasBound_ = false; }
		if (!matched || !ui_ || !UiRevoked()) ui_.reset();
	}

	// M5 匹配之后（B3/B4）：普通 Up 停止本笔但保留范围；取消完全解绑。保护窗口内不发命令（W1）。
	void OnCanvasContactEnd(bool cancelled) noexcept
	{
		CheckOwner();
		deferredRange_.reset();
		if (Protected(Now()))
		{
			canvasBound_ = false;
			return;
		}
		// 已撤销或已到期的 Click 同 E1：B3 停止播放，B4（取消）解绑；残留绑定由下一次范围请求或 Click 解除。
		HAPTIC_TRACE_SITE(3);
		Stop();
		presetWithheld_ = false; // 同 E2a：Up 之后不预设，直到下一次范围请求
		HAPTIC_TRACE_SITE(4);
		if (cancelled) { Detach(); canvasBound_ = false; }
		ui_.reset();
	}

	// 准入 seal（B5）：调用方已重置画布范围。保护窗口内不解绑（W1：工作区切换不截断已发出的按钮震动）。
	void OnSeal() noexcept
	{
		CheckOwner();
		deferredRange_.reset();
		// 封口已把悬停范围留作候选（ResetForGate）；门禁关闭可能未被任何触觉段看到（翻页很快），恢复后的服务段补登记。
		rearmPending_ = true;
		if (Protected(Now()))
		{
			canvasBound_ = false;
			return;
		}
		if (backend_)
		{
			HAPTIC_TRACE_SITE(5);
			Detach();
		}
		canvasBound_ = false;
		ui_.reset();
	}

	// 掌触打断（B20）：M18 匹配之后停止，不解绑（Site 标记留在 DC 原位置）。保护窗口内不停止（W1）。
	void OnPalmInterrupt() noexcept
	{
		CheckOwner();
		deferredRange_.reset();
		if (Protected(Now()))
		{
			// DC 中匹配为真时原无结果标记（由紧随的 Stop 确认）；不 Stop 时在此补记匹配结果。
			HAPTIC_TRACE(.point = Haptics::TracePoint::PointerEndResult, .b = 1);
			return;
		}
		Stop();
		presetWithheld_ = false;
	}

	// Run 正常尾部（B21）。
	void OnRunExit() noexcept
	{
		CheckOwner();
		HAPTIC_TRACE_SITE(21);
		if (backend_) Stop();
		ClearClickState();
	}

	// Run 作用域结束（正常返回或异常展开）：原 Run 局部触觉状态在此析构，Click 凭据随之释放。
	void OnRunScopeEnd() noexcept
	{
		ClearClickState();
		ClearHoverState();
		canvasBound_ = false;
	}

	// Pen 的 RouteDown 判定之后（W8，design §5.2、§10.3）：Claimed（控件 / 浮条认领）且为当前绑定笔、范围代际未变、
	// 预设正在生效、无未结束的合格笔划（不停书写波形）、不在 Click 保护期时停止预设（B26）。
	// 路由层记入悬停层，沿用到该笔晚于本次 Down 的可信空中样本（接触期间可信通道不更新）。Rejected 不调用本函数。
	void OnRouteResult(IHapticEnvironment& env, bool claimed, std::uint32_t cursorId, std::int64_t downQpc) noexcept
	{
		CheckOwner();
		if (!cursorId) return;
		// 路由沿用独立于悬停槽，只属于这支笔：其他笔的样本只更新悬停槽，不结束本沿用（Codex E2b r4）。
		const bool wasControl = HoverOnControl(cursorId);
		routeHold_ = RouteHold{ cursorId, downQpc, env.PointerRevision(), claimed };
		if (wasControl != claimed)
			HAPTIC_TRACE(.point = Haptics::TracePoint::HoverLayer, .a = claimed ? 1u : 0u, .b = cursorId, .text = "route");
		if (!claimed || !canvasBound_ || canvasPointer_.cursorId != cursorId || canvasRevision_ != env.PointerRevision() ||
			!presetActive_ || Protected(Now()) || env.UnfinishedEligiblePen()) return;
		HapticDiagnostics::Log("hover_stop", "cursor=%u reason=claimed", cursorId);
		HAPTIC_TRACE_SITE(26);
		Stop();
		presetWithheld_ = true;
	}

	// 识别纠正的确认 Click（合入 feature/recognition）：只发给当前画布绑定、身份与范围代际一致的那支笔；Click 保护期内不发（W1）。
	// 后端按波形去重：连续波形（书写、悬停预设、形状拖动）在播时不先停，Click 覆盖后同一波形不会重发，所以先 Stop，
	// 发送成功后暂停 CorrectionHoldMs 不发连续命令（免得截断 Click），到期由触觉段恢复（书写 TickStroke，悬停预设经屏蔽恢复）。
	bool PlayCorrection(IHapticEnvironment& env, std::uint32_t cursorId, bool& eligible) noexcept
	{
		CheckOwner();
		const auto now = Now();
		eligible = backend_ && env.DrawingHapticsEnabled() && cursorId && canvasBound_ && canvasPointer_.cursorId == cursorId &&
			canvasRevision_ == env.PointerRevision() && !Protected(now);
		if (!eligible) return false;
		const bool continuous = env.UnfinishedEligiblePen() || presetActive_ || shapeDragPlaying_;
		if (continuous)
		{
			const bool preset = presetActive_;
			Stop();
			if (preset) presetWithheld_ = true;
		}
		const bool sent = backend_->PlayDiscrete(HapticDiscreteFeedback::Click, kButtonHapticIntensity);
		if (sent && continuous) correctionHoldUntil_ = now + CorrectionHoldMs;
		return sent;
	}

	// 跳过触觉段或进入等待之前的服务点（W3，转移表 §3、§6.5）：Click 生命周期（#1、#2）与 Click 提取 / 播放（#10–#15）。
	// 不做画布范围处理与延后范围恢复（#3–#9 只在完整触觉段内）。
	void ServiceClicksAndLifecycle(IHapticEnvironment& env) noexcept
	{
		CheckOwner();
		ServiceUiLifecycle();
		if (!clicks_) return;
		ExtractAndServiceClicks(env, Haptics::ButtonContext(clicks_->Run()), false);
	}

	// 仲裁器最近期限距当前触觉时钟的毫秒数：保护窗口结束、待发项首个失效时刻（§6.5）。无期限为空，已到期为 0。
	std::optional<double> NextDeadlineMs() noexcept
	{
		CheckOwner();
		if (mailboxBacklog_) return 0.0;
		std::uint64_t deadline = (std::numeric_limits<std::uint64_t>::max)();
		const auto now = Now();
		if (ui_) deadline = ui_->sentAt + ClickProtectMs + 1;
		if (correctionHoldUntil_ > now) deadline = (std::min)(deadline, correctionHoldUntil_); // 纠正暂停到期恢复连续波形
		for (std::size_t index = 0; index < pendingCount_; ++index)
		{
			const auto& item = pending_[index];
			deadline = (std::min)({ deadline, item.activatedAt + Haptics::ClickLifetimeMs + 1, item.click->downAt + Haptics::ContactLifetimeMs + 1 });
		}
		if (deadline == (std::numeric_limits<std::uint64_t>::max)()) return std::nullopt;
		return deadline > now ? static_cast<double>(deadline - now) : 0.0;
	}

	// 触觉段（B6–B19）。
	void ServiceFrame(IHapticEnvironment& env) noexcept
	{
		CheckOwner();
		HAPTIC_TRACE(.point = Haptics::TracePoint::Section);
		backend_->LogDiagnosticsSnapshot();
		const auto context = Haptics::ButtonContext(clicks_ ? clicks_->Run() : 0);
		const auto canvasRevision = env.PointerRevision();
		const bool continuousAllowed = env.FrameContinuousAllowed();
		// 门禁恢复边沿（实机 12-11）：关闭期间进入范围的笔范围已被清掉；RTS 模式下笔一直悬停不会再有 Enter，
		// 用关闭时保留的候选在当前目标窗口重建一次范围请求，本段随后的 TakePointer 照常绑定与预设。
		// 恢复时 RTS 接触尚未结束（恢复后紧接落笔）则保留候选，接触结束后的服务段再试（Codex r2）。
		if (continuousAllowed && !previousContinuousAllowed_ && !canvasBound_) rearmPending_ = true;
		if (!continuousAllowed || canvasBound_) rearmPending_ = false;
		previousContinuousAllowed_ = continuousAllowed;
		if (rearmPending_)
		{
			const int rearmed = env.RearmPointer();
			if (rearmed >= 0)
			{
				rearmPending_ = false;
				HapticDiagnostics::Log("canvas_rearm", "reason=gate_open rearmed=%d", rearmed);
			}
		}
		// 绘制开关不作废范围身份，也不停止独立按钮反馈；恢复时允许重设悬停波形。
		const bool drawingReenabled = env.DrawingHapticsEnabled() && !previousDrawingHapticsEnabled_;
		HAPTIC_TRACE_SITE(7);
		if (!env.DrawingHapticsEnabled() && previousDrawingHapticsEnabled_ && canvasBound_)
			Stop();
		previousDrawingHapticsEnabled_ = env.DrawingHapticsEnabled();
		const bool leave = env.TakePointerLeave();
		HAPTIC_TRACE(.point = Haptics::TracePoint::PointerTakeLeave, .a = leave);
		// Hover 预设也属于连续反馈；Selection/隐藏/Pan 无需等第一笔才停止。
		HAPTIC_TRACE_SITE(8);
		if (Haptics::CanvasBindingInvalid(canvasBound_, leave, continuousAllowed, canvasRevision_ == canvasRevision))
		{
			HapticDiagnostics::Log("canvas_detach", "leave=%d allowed=%d bound=%d revision_match=%d tool_match=%d source_current=%d", leave, continuousAllowed, canvasBound_, canvasRevision_ == canvasRevision, presetTool_ == env.ActiveTool(), 1);
			Detach();
			canvasBound_ = false;
			ui_.reset();
		}
		else ServiceUiLifecycle(); // 画布绑定与 Click 归属互斥：Click 播放时画布未绑定（#1、#2）
		// 延后范围随 Leave 与门禁关闭失效（§6.1）。
		if (leave || !continuousAllowed) deferredRange_.reset();
		RefreshHoverLayer(env, leave);
		Haptics::CanvasPointerRequest pointer;
		const bool tookPointer = env.TakePointer(pointer);
		if (tookPointer)
		{
			HAPTIC_TRACE(.point = Haptics::TracePoint::PointerTake, .a = pointer.pointerId, .b = pointer.cursorId, .c = pointer.revision, .value = (pointer.eraserHint ? 1 : 0) | (pointer.inContact ? 2 : 0));
			if (HapticDiagnostics::Enabled()) env.LogCanvasPointer(pointer, continuousAllowed);
			// 路由之后新建（代际更新）且不在接触中的同笔范围请求，说明笔已抬起并重新悬停（无 Leave、无可信样本时的结束条件，
			// Codex E2b r5/r6）。路由前入队的旧请求与 Begin 重投的旧范围代际不更新，接触中的新范围也保留沿用。
			// 门禁恢复补登记重建的范围不是重入（笔未离开），沿用保持到可信样本或真正的重入（实机 12-11）。
			if (routeHold_ && routeHold_->cursor == pointer.cursorId && !pointer.inContact && !pointer.rearmed && pointer.revision > routeHold_->revision)
				EndRouteHoldOnReentry(pointer.cursorId);
			if (Protected(Now())) TakeRangeWhileProtected(env, pointer, continuousAllowed);
			else
			{
				deferredRange_.reset();
				// 同范围 RTS Down 保留悬停时取得的控制器；仅新范围或失败重试重新解析设备。
				const bool reuseBinding = canvasBound_ && Haptics::SameCanvasBinding(canvasPointer_, pointer);
				HAPTIC_TRACE_SITE(9);
				if (!reuseBinding) { Detach(); canvasBound_ = false; }
				ui_.reset();
				presetTool_ = env.ActiveTool();
				auto feedback = pointer.eraserHint ? HapticContinuousFeedback::InkContinuous :
					ResolveContinuousHapticFeedback(HapticToolForDrawingTool(presetTool_));
				bool identityMatches = true;
				for (std::size_t index = 0, count = env.ActiveCount(); index < count; ++index)
				{
					if (env.ActiveStrokeSkipped(index)) continue;
					const auto& source = env.ActiveStrokeSource(index);
					identityMatches = identityMatches && env.ActiveStrokeEligible(index) && source.cursorId == pointer.cursorId &&
						source.recognition != SpeedEraser::SourceRecognition::Unknown && source.recognition != SpeedEraser::SourceRecognition::Conflict;
					feedback = env.ActiveStrokeFeedback(index);
				}
				const bool candidate = continuousAllowed && pointer.cursorId && identityMatches &&
					pointer.revision == env.PointerRevision();
				if (HapticDiagnostics::Enabled()) HapticDiagnostics::Log("canvas_gate", "pointer=%u cursor=%u candidate=%d identity_match=%d contacts=%u revision_match=%d", pointer.pointerId, pointer.cursorId, candidate, identityMatches, env.PenContacts(), pointer.revision == env.PointerRevision());
				HAPTIC_TRACE_SITE(10);
				if (!candidate && reuseBinding) { Detach(); canvasBound_ = false; }
				HAPTIC_TRACE_SITE(11);
				if (candidate && (reuseBinding || Attach(pointer.pointerId)))
				{
					canvasPointer_ = pointer;
					canvasRevision_ = pointer.revision;
					canvasBound_ = true;
					HAPTIC_TRACE_SITE(12);
					if (CanvasHapticsAvailable(env)) TickPreset(env, feedback, pointer.cursorId, pointer.rearmed);
				}
			}
		}
		if (CanvasHapticsAvailable(env))
		{
			for (std::size_t index = 0, count = env.ActiveCount(); index < count; ++index)
			{
				if (env.ActiveStrokeSkipped(index)) continue;
				const auto& source = env.ActiveStrokeSource(index);
				HAPTIC_TRACE_SITE(13);
				if (env.ActiveStrokeEligible(index) && source.cursorId == canvasPointer_.cursorId &&
					source.recognition != SpeedEraser::SourceRecognition::Unknown && source.recognition != SpeedEraser::SourceRecognition::Conflict)
					TickStroke(env.ActiveStrokeFeedback(index));
				else
				{
					env.ResetPointer(); Detach(); canvasBound_ = false;
					deferredRange_.reset();
				}
			}
		}
		ServiceShapeDrag(env);
		// Up 已停止后，下次匹配的 RTS Down 会重排范围请求；工具变化无需再次等待 Enter。
		HAPTIC_TRACE_SITE(15);
		if (CanvasHapticsAvailable(env) && (drawingReenabled || presetTool_ != env.ActiveTool()) && env.PenContacts() == 0)
		{
			presetTool_ = env.ActiveTool();
			TickPreset(env, canvasPointer_.eraserHint ? HapticContinuousFeedback::InkContinuous :
				ResolveContinuousHapticFeedback(HapticToolForDrawingTool(presetTool_)), canvasPointer_.cursorId, canvasPointer_.rearmed);
		}
		// 保护窗口结束后恢复延后的范围预设（#9）；本段取到新请求时已由其取代。
		if (deferredRange_ && !ui_ && !tookPointer) RestoreDeferredRange(env);
		ApplyHoverLayer(env, continuousAllowed);
		// 绑定笔的悬停层未判定（无样本、样本被判旧、通道里是别的笔）：请求下一次可信样本唤醒绘制线程，
		// 保证“下一个可信样本纠正”在静止笔（同坐标样本不触发光标唤醒）上同样成立（§15 契约第 2 条）。
		if (canvasBound_ && canvasPointer_.cursorId && !(routeHold_ && routeHold_->cursor == canvasPointer_.cursorId) &&
			!(hoverKeyValid_ && hoverCursor_ == canvasPointer_.cursorId && hoverLayer_ != HoverLayer::Unknown))
			env.WantFreshHoverSample(hoverSeenSeq_);
		// 门禁失效时范围也作废，之后不能仅凭 RTS Down 复活跨场景旧身份。
		HAPTIC_TRACE(.point = Haptics::TracePoint::PointerReset, .value = !continuousAllowed, .text = "gate");
		if (!continuousAllowed) env.ResetPointerForGate();
		if (clicks_) ExtractAndServiceClicks(env, context, true);
		HAPTIC_TRACE(.point = Haptics::TracePoint::SectionEnd);
	}

private:
	// 已成功发出的按钮点击（转移表 §1 的 `ui_`）。
	struct UiClick
	{
		Haptics::Click click;
		std::uint32_t pointerId = 0;
		std::uint64_t sentAt = 0;
		std::uint64_t backendGen = 0;
	};
	// 已从邮箱取出、尚未播放的 Click；激活时刻在取出时读定，供排序与期限计算。
	struct PendingClick
	{
		Haptics::Click click;
		std::uint64_t activatedAt = 0;
		std::uint64_t serial = 0;
		bool gated = false; // 已记录被门禁阻挡（只记一次）
		bool held = false;  // 已记录被异笔保护窗口阻挡（只记一次）
	};

	// 原 canvasHapticsAvailable：绘制开关、画布绑定与代际，再接门禁部分（短路顺序不变）。
	bool CanvasHapticsAvailable(IHapticEnvironment& env) noexcept
	{
		return env.DrawingHapticsEnabled() && canvasBound_ && canvasRevision_ == env.PointerRevision() && env.CanvasGateOpen();
	}
	std::uint64_t Now() const noexcept { return trace_ ? trace_->Now() : GetTickCount64(); }
	bool CorrectionHeld() const noexcept { return Now() < correctionHoldUntil_; }

	// 后端绑定只经这两处改变，绑定代际随每次成功 Attach 推进（design §10.2）。
	bool Attach(std::uint32_t pointerId) noexcept
	{
		if (!backend_->AttachPointerId(pointerId)) return false;
		attached_ = pointerId;
		++backendGen_;
		return true;
	}
	void Detach() noexcept
	{
		backend_->DetachPointer();
		attached_ = 0;
		presetActive_ = presetWithheld_ = restoreNeedsCanvas_ = false; // 解绑停止已配置的连续波形；预设随绑定一起失效
	}
	// 连续反馈只经 Stop / TickStroke / TickPreset / 恢复（E2b）。presetActive_：最近一次成功的悬停预设 Tick 之后没有 Stop / Detach，
	// 也没有书写 Tick 接管；presetWithheld_：预设因悬停层为 Control 未发或已停止，回到 Canvas 时可恢复。
	void Stop() noexcept
	{
		backend_->StopFeedback();
		presetActive_ = false;
	}
	// 书写波形（B13）：不算悬停预设，B24/B26 不停止它。
	void TickStroke(HapticContinuousFeedback feedback) noexcept
	{
		if (CorrectionHeld()) return; // 纠正 Click 暂停期：到期后的触觉段重新 Tick（Stop 已清后端去重状态）
		backend_->TickContinuous(feedback);
		presetActive_ = presetWithheld_ = false;
	}
	// 形状编辑控制点 / 主体拖动（实机 12-12）：编辑层持有的、已绑定的同一支笔接触期间播 InkContinuous（同书写，后端按波形去重）；
	// 接触结束后停止并登记为屏蔽，笔回到画布悬停时由 ApplyHoverLayer 恢复预设。书写接管或 Click 保护期内不发命令。
	void ServiceShapeDrag(IHapticEnvironment& env) noexcept
	{
		const auto cursor = env.ShapeDragCursor();
		if (cursor && cursor == canvasPointer_.cursorId && CanvasHapticsAvailable(env) && !Protected(Now()) && !env.UnfinishedEligiblePen())
		{
			if (!shapeDragPlaying_) HapticDiagnostics::Log("shape_drag", "cursor=%u phase=begin", cursor);
			TickStroke(HapticContinuousFeedback::InkContinuous);
			shapeDragPlaying_ = true;
			shapeDragCursor_ = cursor;
			shapeDragGen_ = backendGen_;
			return;
		}
		if (!shapeDragPlaying_) return;
		shapeDragPlaying_ = false;
		// 只停本次拖动所在的绑定：其后已重绑（换笔、新范围重新 Attach）或换了笔的绑定不能被旧拖动的结束停掉（Codex r5）。
		const bool sameBinding = canvasBound_ && canvasPointer_.cursorId == shapeDragCursor_ && backendGen_ == shapeDragGen_;
		HapticDiagnostics::Log("shape_drag", "cursor=%u phase=end same_binding=%d", shapeDragCursor_, sameBinding);
		if (!sameBinding || env.UnfinishedEligiblePen() || Protected(Now())) return;
		Stop();
		presetWithheld_ = true;
	}
	// 悬停预设（B12、B15、#9）：悬停层为 Control 且无未结束的合格笔划时只登记绑定、不预设（已生效的预设停止，B24），
	// 回到 Canvas 时由 ApplyHoverLayer 恢复（W7）。书写中（同轮 B12 取的是笔划波形）照原样 Tick。
	// needCanvas（实机 12-11，Codex r2）：门禁恢复补登记的范围在悬停层确认为 Canvas 之前不预设（关门时旧样本已随清除作废，
	// 静止悬停在控件上时层为 Unknown），先登记绑定，确认后由 ApplyHoverLayer 恢复；落笔的书写波形不受影响。
	void TickPreset(IHapticEnvironment& env, HapticContinuousFeedback feedback, std::uint32_t cursorId, bool needCanvas = false) noexcept
	{
		// 纠正 Click 暂停期：登记为屏蔽，到期后由 ApplyHoverLayer 恢复预设（书写中由 TickStroke 恢复）。
		if (CorrectionHeld()) { presetWithheld_ = true; return; }
		const bool writing = env.UnfinishedEligiblePen();
		// 换笔绑定（Codex E2b r2/r3）：新笔的样本在本段 RefreshHoverLayer 时因旧绑定被忽略，预设前用本段已读的样本补判；
		// 该笔处于路由沿用时以沿用为准。
		if (!writing && cursorId && cursorId != hoverCursor_ && !(routeHold_ && routeHold_->cursor == cursorId)) AdoptHoverFor(env, cursorId);
		const bool unconfirmed = needCanvas && !HoverOnControl(cursorId) && !HoverOnCanvas(cursorId);
		if (writing || (!HoverOnControl(cursorId) && !unconfirmed))
		{
			const bool sent = backend_->TickContinuous(feedback);
			presetActive_ = sent && !writing;
			presetWithheld_ = restoreNeedsCanvas_ = false;
			return;
		}
		HapticDiagnostics::Log("hover_withhold", "cursor=%u reason=%s", cursorId, unconfirmed ? "unconfirmed" : "control");
		HAPTIC_TRACE(.point = Haptics::TracePoint::HoverLayer, .a = 2, .b = cursorId, .text = unconfirmed ? "unconfirmed" : "withhold");
		if (presetActive_)
		{
			HAPTIC_TRACE_SITE(24);
			Stop();
		}
		presetWithheld_ = true;
		restoreNeedsCanvas_ = unconfirmed;
	}

	// 硬撤销：凭据失效、Host 停止或按钮开关换代（run 为 0 或变化）。
	bool UiRevoked() const noexcept
	{
		const auto run = clicks_ ? clicks_->Run() : 0;
		return !run || ui_->click->context != Haptics::ButtonContext(run) || !ui_->click->Valid();
	}
	// 保护中：已发出的 Click 未被硬撤销，且距发送不超过 ClickProtectMs。
	bool Protected(std::uint64_t now) const noexcept
	{
		return ui_ && !UiRevoked() && now >= ui_->sentAt && now - ui_->sentAt <= ClickProtectMs;
	}
	// 后端仍绑定在当前 Click 上（之后没有任何 Attach / Detach）。
	bool UiStillAttached() const noexcept
	{
		return ui_ && attached_ != 0 && attached_ == ui_->pointerId && backendGen_ == ui_->backendGen;
	}

	// 转移表 #1、#2：硬撤销立即解绑；保护窗口到期结束归属，仅当后端仍绑定在该 Click 上时解绑（W6）。
	// 解绑只在设备配置过连续波形时 Stop（后端 DetachPointer，实机 12-12），已发出的 Click 自然播完。
	void ServiceUiLifecycle() noexcept
	{
		if (!ui_) return;
		const bool revoked = UiRevoked();
		if (!revoked && Protected(Now())) return;
		const bool detach = revoked || UiStillAttached();
		HapticDiagnostics::Log("click_end", "pointer=%u reason=%s detach=%d", ui_->pointerId, revoked ? "revoked" : "expired", detach);
		if (detach)
		{
			HAPTIC_TRACE_SITE(8);
			Detach();
		}
		canvasBound_ = false;
		ui_.reset();
		if (revoked) deferredRange_.reset();
	}

	// 新发出的 Click 归属：记下发送时刻与当时的后端绑定代际。
	UiClick MakeUiClick(const Haptics::Click& click) noexcept
	{
		return UiClick{ click, click->pointerId, Now(), backendGen_ };
	}

	// 转移表 #4、#5（§6.8）：保护窗口内取到范围请求。读取与 E1 的 M13 分支相同；只有本段即将实际书写的合格笔划
	// 才抢占 Click（W2，命令序列与 E1 相同），否则延后到窗口结束（W1）。
	void TakeRangeWhileProtected(IHapticEnvironment& env, const Haptics::CanvasPointerRequest& pointer, bool continuousAllowed) noexcept
	{
		presetTool_ = env.ActiveTool();
		auto feedback = pointer.eraserHint ? HapticContinuousFeedback::InkContinuous :
			ResolveContinuousHapticFeedback(HapticToolForDrawingTool(presetTool_));
		bool identityMatches = true;
		bool writing = false;
		for (std::size_t index = 0, count = env.ActiveCount(); index < count; ++index)
		{
			if (env.ActiveStrokeSkipped(index)) continue;
			writing = true;
			const auto& source = env.ActiveStrokeSource(index);
			identityMatches = identityMatches && env.ActiveStrokeEligible(index) && source.cursorId == pointer.cursorId &&
				source.recognition != SpeedEraser::SourceRecognition::Unknown && source.recognition != SpeedEraser::SourceRecognition::Conflict;
			feedback = env.ActiveStrokeFeedback(index);
		}
		const bool candidate = continuousAllowed && pointer.cursorId && identityMatches &&
			pointer.revision == env.PointerRevision();
		if (HapticDiagnostics::Enabled()) HapticDiagnostics::Log("canvas_gate", "pointer=%u cursor=%u candidate=%d identity_match=%d contacts=%u revision_match=%d protected=1", pointer.pointerId, pointer.cursorId, candidate, identityMatches, env.PenContacts(), pointer.revision == env.PointerRevision());
		// B13 实际 Tick 的门禁同样成立才算合格书写；Begin 后被 Pan 吞掉或建笔失败时没有这样的笔划，不抢占。
		if (!(candidate && writing && env.DrawingHapticsEnabled() && env.CanvasGateOpen()))
		{
			deferredRange_ = DeferredRange{ pointer, clicks_ ? clicks_->Run() : 0, backendGen_ };
			return;
		}
		deferredRange_.reset();
		HAPTIC_TRACE_SITE(9);
		Detach();
		canvasBound_ = false;
		ui_.reset();
		HAPTIC_TRACE_SITE(11);
		if (Attach(pointer.pointerId))
		{
			canvasPointer_ = pointer;
			canvasRevision_ = pointer.revision;
			canvasBound_ = true;
			HAPTIC_TRACE_SITE(12);
			if (CanvasHapticsAvailable(env)) TickPreset(env, feedback, pointer.cursorId, pointer.rearmed);
		}
	}

	// 转移表 #9（§6.1、§6.8）：保护窗口结束后恢复延后的范围预设。全部条件成立才 Attach；Attach 后复查范围代际与门禁，
	// 成立才登记绑定并预设，否则立即解绑。候选在任何情况下都只用一次。
	void RestoreDeferredRange(IHapticEnvironment& env) noexcept
	{
		const auto deferred = *deferredRange_;
		const auto& range = deferred.range;
		deferredRange_.reset();
		// Attach 前后都核对：范围代际、按钮 run（Attach 期间可能换代）、门禁与绘制开关。
		const auto stillValid = [&] {
			return range.revision == env.PointerRevision() && deferred.run == (clicks_ ? clicks_->Run() : 0) &&
				env.FrameContinuousAllowed() && env.CanvasGateOpen() && env.DrawingHapticsEnabled();
		};
		// 候选只属于登记它的那次保护：其后任何 Attach（新 Click 或画布）或按钮 run 变化都使其作废。
		if (attached_ != 0 || deferred.backendGen != backendGen_ || !range.cursorId || !stillValid() || env.UnfinishedEligiblePen()) return;
		HapticDiagnostics::Log("canvas_restore", "pointer=%u cursor=%u revision=%llu", range.pointerId, range.cursorId, static_cast<unsigned long long>(range.revision));
		HAPTIC_TRACE_SITE(22);
		if (!Attach(range.pointerId)) return;
		if (!stillValid())
		{
			HAPTIC_TRACE_SITE(22);
			Detach();
			canvasBound_ = false;
			return;
		}
		canvasPointer_ = range;
		canvasRevision_ = range.revision;
		canvasBound_ = true;
		presetTool_ = env.ActiveTool();
		HAPTIC_TRACE_SITE(23);
		TickPreset(env, range.eraserHint ? HapticContinuousFeedback::InkContinuous :
			ResolveContinuousHapticFeedback(HapticToolForDrawingTool(presetTool_)), range.cursorId, range.rearmed);
	}

	// —— 悬停层（E2b，research/e2b-hover-layer.md §2）——
	bool HoverOnControl(std::uint32_t cursorId) const noexcept
	{
		if (!cursorId) return false;
		if (routeHold_ && routeHold_->cursor == cursorId) return routeHold_->claimed;
		return hoverLayer_ == HoverLayer::Control && hoverCursor_ == cursorId;
	}
	// 补登记预设的 Canvas 确认：只认门禁重置之后的可信悬停命中（重置推进 Leave 时刻，旧样本不再采信）；
	// 同笔的路由沿用（上一笔的 Canvas 路由）不算确认，Claimed 沿用照样阻止（Codex r4）。Unknown 不算。
	bool HoverOnCanvas(std::uint32_t cursorId) const noexcept
	{
		if (!cursorId || (routeHold_ && routeHold_->cursor == cursorId)) return false;
		return hoverLayer_ == HoverLayer::Canvas && hoverCursor_ == cursorId;
	}
	void SetHoverLayer(HoverLayer layer, std::uint32_t cursorId, const char* reason) noexcept
	{
		const bool wasControl = hoverLayer_ == HoverLayer::Control;
		const auto previousCursor = hoverCursor_;
		hoverLayer_ = layer;
		hoverCursor_ = layer == HoverLayer::Unknown ? 0 : cursorId;
		const bool control = layer == HoverLayer::Control;
		if (wasControl != control || (control && previousCursor != cursorId))
			HAPTIC_TRACE(.point = Haptics::TracePoint::HoverLayer, .a = control ? 1u : 0u, .b = control ? cursorId : previousCursor, .text = reason);
	}
	// 每个触觉段只读一次可信通道、至多一次层命中：样本坐标、笔、上层提交键与绑定代际都未变化时沿用上次结果（静止样本 0 次）。
	// Leave → Unknown 并结束路由沿用，Leave 时的样本此后不再采信；样本无效 → 悬停槽 Unknown；读取竞争失败保持现状。
	// 可信通道是单槽：已绑定时其他笔的样本不改变绑定笔的层（留给本段换绑后的补判）。路由沿用只由所属笔晚于 Down 的样本结束。
	void RefreshHoverLayer(IHapticEnvironment& env, bool leave) noexcept
	{
		hoverHitThisSection_ = false;
		hoverSectionSample_.reset();
		// 每段都读最近一次清除范围的时刻（不依赖 Leave 标志：标志可能被同段的 TakePointer 清掉，Codex E2b r10）。
		// qpc 不晚于它的样本不再采信；晚于它的（另一支笔或重入）照常判定（Codex E2b r8/r9）。
		if (const auto leaveQpc = env.PointerLeaveQpc(); leaveQpc > hoverLeaveQpc_)
		{
			hoverLeaveQpc_ = leaveQpc;
			hoverKeyValid_ = false;
		}
		DrawingCursorSample sample;
		const bool read = env.TrustedHoverSample(sample);
		if (read) hoverSeenSeq_ = sample.sequence;
		if (leave)
		{
			// Leave 不带笔身份（可能是另一支笔离开），不结束路由沿用（Codex E2b r7）；沿用所属笔回来时必然新建范围，由重入结束。
			hoverKeyValid_ = false;
			SetHoverLayer(HoverLayer::Unknown, 0, "leave");
		}
		if (!read) return;
		if (!sample.valid || sample.sequence <= hoverStaleUpTo_ || sample.qpc <= hoverLeaveQpc_ || !sample.source.cursorId)
		{
			hoverKeyValid_ = false;
			SetHoverLayer(HoverLayer::Unknown, 0, "no-sample");
			return;
		}
		hoverSectionSample_ = sample;
		const auto cursor = sample.source.cursorId;
		if (canvasBound_ && canvasPointer_.cursorId && cursor != canvasPointer_.cursorId) return;
		if (routeHold_ && routeHold_->cursor == cursor)
		{
			if (sample.qpc <= routeHold_->qpc) return; // Down 之前发布的样本不结束沿用
			routeHold_.reset();
			hoverKeyValid_ = false; // 结束沿用必须重新命中，不沿用旧键
		}
		HitHoverSample(env, sample);
	}
	// 去重后命中一次：键 = 坐标、笔、上层提交键、绑定代际。
	void HitHoverSample(IHapticEnvironment& env, const DrawingCursorSample& sample) noexcept
	{
		const auto cursor = sample.source.cursorId;
		const auto layers = env.UpperLayerKey();
		if (hoverKeyValid_ && hoverKeyX_ == sample.x && hoverKeyY_ == sample.y && hoverKeyCursor_ == cursor &&
			hoverKeyLayers_ == layers && hoverKeyBinding_ == backendGen_)
			return;
		hoverKeyValid_ = true;
		hoverKeyX_ = sample.x;
		hoverKeyY_ = sample.y;
		hoverKeyCursor_ = cursor;
		hoverKeyLayers_ = layers;
		hoverKeyBinding_ = backendGen_;
		hoverHitThisSection_ = true;
		const bool control = env.HoverHitsControl(sample.x, sample.y);
		SetHoverLayer(control ? HoverLayer::Control : HoverLayer::Canvas, cursor, "hit");
	}
	// 沿用所属笔重入（路由后新建的非接触范围）：结束沿用，并丢弃这支笔 Down 之前的悬停结果与仍留在通道里的旧样本，
	// 新的层只由重入后的可信样本决定（Codex E2b r7）。
	void EndRouteHoldOnReentry(std::uint32_t cursorId) noexcept
	{
		const auto downQpc = routeHold_->qpc;
		routeHold_.reset();
		hoverKeyValid_ = false;
		// 只作废 Down 之前的旧样本；晚于 Down 的样本（重入前后的悬停）照常判定（Codex E2b r11）。
		if (hoverSectionSample_ && hoverSectionSample_->source.cursorId == cursorId && hoverSectionSample_->qpc <= downQpc)
		{
			hoverStaleUpTo_ = (std::max)(hoverStaleUpTo_, hoverSectionSample_->sequence);
			hoverSectionSample_.reset();
		}
		if (hoverCursor_ == cursorId) SetHoverLayer(HoverLayer::Unknown, 0, "reentry");
	}

	// 预设前补判指定笔：只用本段 RefreshHoverLayer 已读到的样本（不再读通道），且本段尚未命中；该样本须正是这支笔。
	// 本段读不到新笔样本时层为 Unknown，照原样预设，下一段命中后由 B24 修正（§5 时序局限）。
	void AdoptHoverFor(IHapticEnvironment& env, std::uint32_t cursorId) noexcept
	{
		if (hoverHitThisSection_ || !hoverSectionSample_ || hoverSectionSample_->source.cursorId != cursorId) return;
		HitHoverSample(env, *hoverSectionSample_);
	}
	// 层边沿（W7）：Canvas→Control 停止正在生效的预设（保留绑定）；Control→Canvas 恢复被屏蔽的预设。
	// 只在已绑定、无笔接触与未结束合格笔划、非 Click 保护期时执行；书写中的波形由 B13 负责。
	void ApplyHoverLayer(IHapticEnvironment& env, bool continuousAllowed) noexcept
	{
		if (!canvasBound_ || Protected(Now()) || CorrectionHeld() || env.PenContacts() != 0 || env.UnfinishedEligiblePen()) return;
		const bool control = HoverOnControl(canvasPointer_.cursorId);
		if (control && presetActive_)
		{
			HapticDiagnostics::Log("hover_stop", "cursor=%u reason=control", canvasPointer_.cursorId);
			HAPTIC_TRACE_SITE(24);
			Stop();
			presetWithheld_ = true;
		}
		// 补登记建立的绑定始终要求确认 Canvas 才恢复（不只看屏蔽时的原因，Codex r3）。
		else if (!control && presetWithheld_ && (!(restoreNeedsCanvas_ || canvasPointer_.rearmed) || HoverOnCanvas(canvasPointer_.cursorId)) &&
			continuousAllowed && CanvasHapticsAvailable(env))
		{
			HapticDiagnostics::Log("hover_restore", "cursor=%u", canvasPointer_.cursorId);
			presetTool_ = env.ActiveTool();
			HAPTIC_TRACE_SITE(25);
			presetActive_ = backend_->TickContinuous(canvasPointer_.eraserHint ? HapticContinuousFeedback::InkContinuous :
				ResolveContinuousHapticFeedback(HapticToolForDrawingTool(presetTool_)));
			presetWithheld_ = restoreNeedsCanvas_ = false;
		}
	}
	void ClearHoverState() noexcept
	{
		hoverLayer_ = HoverLayer::Unknown;
		hoverCursor_ = 0;
		hoverKeyValid_ = hoverHitThisSection_ = false;
		hoverSectionSample_.reset();
		routeHold_.reset();
		presetActive_ = presetWithheld_ = false;
	}

	// 提取与服务：队列满而停止提取、服务后又腾出槽位时，本次至多再提取一次（不让持续补满的发布者拖住绘制线程）；
	// 仍有余项时记为积压，NextDeadlineMs 返回 0 使下一次等待立即返回、下一服务点继续（余项的唤醒可能已被消费）。
	// 队列仍满时各项都有期限，等待按期限唤醒。
	void ExtractAndServiceClicks(IHapticEnvironment& env, Haptics::Context context, bool traceEmpty) noexcept
	{
		mailboxBacklog_ = false;
		for (unsigned round = 0; round < 2; ++round)
		{
			const bool full = ExtractClicks(context, traceEmpty);
			ServiceClicks(env);
			if (!full || pendingCount_ >= MaxPendingClicks) return;
		}
		mailboxBacklog_ = true;
	}

	// 转移表 #10（§6.6）：取到邮箱空或队列满；按（激活时刻，取出序）稳定插入。返回是否因队列满而停止。
	// traceEmpty：完整触觉段照原记录末次空取（轨迹的 click0 计数）；跳过路径只记录有结果的提取。
	bool ExtractClicks(Haptics::Context context, bool traceEmpty) noexcept
	{
		while (pendingCount_ < MaxPendingClicks)
		{
			Haptics::ClickTakeDiagnostics dropped;
			auto click = clicks_->Take(context, Now(),
				(HapticDiagnostics::Enabled() || trace_) ? &dropped : nullptr);
			if (click || dropped.dropped || traceEmpty)
				HAPTIC_TRACE(.point = Haptics::TracePoint::ClickTake, .a = dropped.dropped, .b = dropped.lastPointerId, .object = click.get(), .text = dropped.lastReason);
			if (dropped.dropped)
				HapticDiagnostics::Log("click_drop", "count=%u last_pointer=%u reason=%s",
					dropped.dropped, dropped.lastPointerId, dropped.lastReason);
			if (!click) return false;
			PendingClick item{ std::move(click), 0, ++pendingSerial_ };
			item.activatedAt = item.click->ActivatedAt();
			std::size_t at = pendingCount_;
			while (at > 0 && pending_[at - 1].activatedAt > item.activatedAt)
			{
				pending_[at] = std::move(pending_[at - 1]);
				--at;
			}
			pending_[at] = std::move(item);
			++pendingCount_;
		}
		return true;
	}

	// 转移表 #11–#15：先丢弃失效项，再按序服务。门禁对所有待发项相同（关闭即整体保留）；保护窗口内同笔直接 Click，异笔保留。
	void ServiceClicks(IHapticEnvironment& env) noexcept
	{
		if (!pendingCount_) return;
		for (std::size_t index = 0; index < pendingCount_;)
			if (!DropIfInactive(index)) ++index;
		if (pendingCount_ && env.ClickGateClosed())
		{
			for (std::size_t index = 0; index < pendingCount_; ++index)
			{
				auto& item = pending_[index];
				if (item.gated) continue;
				item.gated = true;
				HapticDiagnostics::Log("click_gate", "pointer=%u reason=active_or_pan_or_quarantine", item.click->pointerId);
				HAPTIC_TRACE(.point = Haptics::TracePoint::ClickGate, .object = item.click.get());
			}
			return;
		}
		for (std::size_t index = 0; index < pendingCount_;)
		{
			auto& item = pending_[index];
			if (Protected(Now()))
			{
				if (!(UiStillAttached() && item.click->pointerId == ui_->pointerId))
				{
					// #14：异笔等窗口结束或自身期限。
					if (!item.held)
					{
						item.held = true;
						HapticDiagnostics::Log("click_hold", "pointer=%u owner=%u", item.click->pointerId, ui_->pointerId);
						HAPTIC_TRACE(.point = Haptics::TracePoint::ClickHold, .object = item.click.get());
					}
					++index;
					continue;
				}
				// #13：同笔且后端仍绑定在当前 Click 上：直接 Click（不 Detach）；失败只丢弃本项，保留原归属。
				HAPTIC_TRACE(.point = Haptics::TracePoint::ClickPass, .object = item.click.get());
				const bool current = item.click->Current(Haptics::ButtonContext(clicks_->Run()), Now());
				HAPTIC_TRACE_SITE(18);
				const bool sent = current && backend_->PlayDiscrete(HapticDiscreteFeedback::Click, kButtonHapticIntensity);
				HapticDiagnostics::Log("click_consume", "pointer=%u attached=1 current=%d sent=%d direct=1", item.click->pointerId, current, sent);
				if (sent) ui_ = MakeUiClick(item.click);
				ErasePending(index);
				continue;
			}
			// #15：同 E1。先复查本项有效期（前一项的慢速 Attach / 发送可能使其过期），过期即丢弃、不动后端。
			// Attach / 发送失败即解绑并丢弃本项，继续下一项（已执行的 D 使旧归属失效）。
			if (DropIfInactive(index)) continue;
			HAPTIC_TRACE(.point = Haptics::TracePoint::ClickPass, .object = item.click.get());
			HAPTIC_TRACE_SITE(16);
			Detach();
			canvasBound_ = false;
			ui_.reset();
			HAPTIC_TRACE_SITE(17);
			const bool attached = Attach(item.click->pointerId);
			const bool current = attached && item.click->Current(Haptics::ButtonContext(clicks_->Run()), Now());
			HAPTIC_TRACE_SITE(18);
			const bool sent = current && backend_->PlayDiscrete(HapticDiscreteFeedback::Click, kButtonHapticIntensity);
			HapticDiagnostics::Log("click_consume", "pointer=%u attached=%d current=%d sent=%d", item.click->pointerId, attached, current, sent);
			HAPTIC_TRACE_SITE(19);
			if (sent) ui_ = MakeUiClick(item.click);
			else Detach();
			ErasePending(index);
		}
	}

	// #11：本项已失效（撤销、run 变化、激活 250 ms 或按下 5000 ms 期限已过）则记录并移出队列。
	bool DropIfInactive(std::size_t index) noexcept
	{
		auto& item = pending_[index];
		const auto current = Haptics::ButtonContext(clicks_->Run());
		const auto now = Now();
		if (item.click->Current(current, now)) return false;
		const char* reason = Haptics::ClickInactiveReason(*item.click, current, now);
		HapticDiagnostics::Log("click_drop", "count=1 last_pointer=%u reason=%s pending=1", item.click->pointerId, reason);
		HAPTIC_TRACE(.point = Haptics::TracePoint::ClickExpire, .a = item.click->pointerId, .object = item.click.get(), .text = reason);
		ErasePending(index);
		return true;
	}
	void ErasePending(std::size_t index) noexcept
	{
		for (; index + 1 < pendingCount_; ++index) pending_[index] = std::move(pending_[index + 1]);
		pending_[--pendingCount_] = {};
	}
	void ClearClickState() noexcept
	{
		mailboxBacklog_ = false;
		ui_.reset();
		for (std::size_t index = 0; index < pendingCount_; ++index) pending_[index] = {};
		pendingCount_ = 0;
		deferredRange_.reset();
	}

	// 所有入口只在绘制线程（Run 所在线程）执行；Debug 下核对。
	void RegisterOwner() noexcept
	{
#if defined(_DEBUG)
		owner_ = std::this_thread::get_id();
#endif
	}
	void CheckOwner() const noexcept
	{
#if defined(_DEBUG)
		if (owner_ != std::thread::id{} && owner_ != std::this_thread::get_id()) std::abort();
#endif
	}

	IHapticBackend* backend_ = nullptr;
	Haptics::ClickMailbox* clicks_ = nullptr;
	Haptics::ITraceSink* trace_ = nullptr;
	// 画布状态（原 Run 局部触觉状态）。
	bool canvasBound_ = false;
	bool previousDrawingHapticsEnabled_ = true;
	bool previousContinuousAllowed_ = true; // 门禁恢复边沿（补登记范围）
	bool rearmPending_ = false;             // 门禁已恢复、补登记待接触结束后再试
	bool shapeDragPlaying_ = false;         // 形状编辑拖动正在播书写波形
	std::uint32_t shapeDragCursor_ = 0;     // 该拖动所在绑定的笔与绑定代际（结束时只停同一绑定）
	std::uint64_t shapeDragGen_ = 0;
	std::uint64_t correctionHoldUntil_ = 0;  // 识别纠正 Click 之后暂停连续波形到此时刻（触觉时钟）
	std::uint64_t canvasRevision_ = 0;
	Haptics::CanvasPointerRequest canvasPointer_;
	DrawingTool presetTool_ = DrawingTool::Pen;
	// 后端绑定（仲裁器视角）：当前绑定的 pointer 与绑定代际。
	std::uint32_t attached_ = 0;
	std::uint64_t backendGen_ = 0;
	// Click 归属、待发队列与保护窗口内延后的范围请求。
	std::optional<UiClick> ui_;
	std::array<PendingClick, MaxPendingClicks> pending_{};
	std::size_t pendingCount_ = 0;
	std::uint64_t pendingSerial_ = 0;
	bool mailboxBacklog_ = false; // 本次服务后邮箱可能仍有未提取的余项
	// 保护窗口内延后的范围请求，连同登记时的按钮 run 与后端绑定代际（#9 恢复前核对）。
	struct DeferredRange
	{
		Haptics::CanvasPointerRequest range;
		std::uint64_t run = 0;
		std::uint64_t backendGen = 0;
	};
	std::optional<DeferredRange> deferredRange_;
	// 悬停层（E2b）与连续反馈状态。
	HoverLayer hoverLayer_ = HoverLayer::Unknown;
	std::uint32_t hoverCursor_ = 0;          // 层结果所属笔
	std::uint64_t hoverStaleUpTo_ = 0;       // 序号不大于它的样本不再采信（重入笔的旧样本）
	std::int64_t hoverLeaveQpc_ = 0;         // 最近一次 Leave 的 QPC 时刻：不晚于它的样本不再采信
	std::uint64_t hoverSeenSeq_ = 0;         // 本段读到的可信样本序号（补醒复查用）
	// 路由沿用：Pen 路由结果（Claimed 视同 Control），沿用到该笔 qpc 晚于 Down 的可信空中样本或该笔路由后新建的非接触范围请求。
	struct RouteHold
	{
		std::uint32_t cursor = 0;
		std::int64_t qpc = 0;
		std::uint64_t revision = 0; // 路由时的范围代际
		bool claimed = false;
	};
	std::optional<RouteHold> routeHold_;
	bool hoverKeyValid_ = false;
	float hoverKeyX_ = 0.0f, hoverKeyY_ = 0.0f;
	std::uint32_t hoverKeyCursor_ = 0;
	std::uint64_t hoverKeyLayers_ = 0, hoverKeyBinding_ = 0;
	bool hoverHitThisSection_ = false;                     // 本段已做过层命中
	std::optional<DrawingCursorSample> hoverSectionSample_; // 本段读到的有效可信样本（补判只用它）
	bool presetActive_ = false;              // 最近一次 Tick 之后没有 Stop / Detach
	bool presetWithheld_ = false;            // 预设因悬停层为 Control 未发或已停止，回到 Canvas 时恢复
	bool restoreNeedsCanvas_ = false;        // 被屏蔽的是补登记预设：恢复须悬停层确认为 Canvas
#if defined(_DEBUG)
	std::thread::id owner_{};
#endif
};
