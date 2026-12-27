// 在 drawing_controller 实现单元内使用，所有成员只在绘制线程访问。
struct ShapeContactGroup
{
	struct Member { RoutedContactId id; uint64_t ticket; };
	std::vector<Member> contacts;
	InputDeviceType source{};
	bool body = false;

	bool CanBegin(InputDeviceType device, RoutedContactId id, bool bodyHit) const
	{
		if (contacts.size() >= 16 || std::any_of(contacts.begin(), contacts.end(), [&](const Member& c) {
			return c.id.contextId == id.contextId && c.id.contactId == id.contactId;
		})) return false;
		return contacts.empty() || (source == InputDeviceType::Touch && device == source && body && bodyHit);
	}

	bool Begin(const RoutedContactEvent& down, bool bodyHit)
	{
		if (!CanBegin(down.source, down.id, bodyHit)) return false;
		if (contacts.empty()) { source = down.source; body = bodyHit; }
		contacts.push_back({down.id,down.ticket});
		return true;
	}

	bool Reserve(const RoutedContactEvent& down, bool bodyHit, const ShapeUiRuntime& runtime, uint64_t committedSession)
	{
		// 已提交像素仍挡住画布；旧会话不能取得票据或改变新会话的按压态。
		const uint64_t liveSession = runtime.construction && runtime.construction->session.Status().active
			? runtime.construction->identity.session : runtime.editor.identity.session;
		return committedSession && committedSession == liveSession && down.source != InputDeviceType::MouseRight && Begin(down,bodyHit);
	}

	auto Find(const RoutedContactId& id)
	{
		return std::find_if(contacts.begin(),contacts.end(),[&](const Member& c) {
			return c.id.contextId == id.contextId && c.id.contactId == id.contactId && c.id.generation == id.generation;
		});
	}
	bool Cancel(const RoutedContactId& id)
	{
		if (Find(id) == contacts.end()) return false;
		contacts.clear();
		return true;
	}
	bool End(const RoutedContactEvent& event)
	{
		const auto it = Find(event.id);
		if (it == contacts.end() || !event.ticket || it->ticket != event.ticket) return false;
		contacts.erase(it);
		return true;
	}
};

class ShapeEditorLayer final : public IInputHitProvider
{
public:
	using Clock = std::chrono::steady_clock;
	using ActionQueue = std::vector<std::shared_ptr<const ShapeUiAction>>;
	ShapeEditorLayer(TransparentPresentationController& presenter, ContactInputCoordinator& input,
		WindowController& window, const ShapeUiRuntime& runtime, ActionQueue& actions, int64_t frequency, std::atomic<uint64_t>* hitGenerationProbe)
		: presenter_(presenter), input_(input), window_(window), runtime_(runtime), frequency_(frequency), page_(presenter.SceneTarget().canvasViews.front().content.identity),
		  hitGenerationProbe_(hitGenerationProbe)
	{
		content_.SetActionSink([&actions](const ShapeUiAction& action) {
			actions.push_back(std::make_shared<const ShapeUiAction>(action));
		});
	}

	void Attach()
	{
		auto& target = presenter_.SceneTarget();
		target.inputRouter.Register(LayerKind::ShapeEditor,*this);
		presenter_.SetLayerPainter([this](LayerKind kind, size_t index, ID2D1DeviceContext* dc, uint64_t generation) {
			if (kind != LayerKind::ShapeEditor || index >= screenTiles_.size()) return E_UNEXPECTED;
			return content_.DrawLayerTile(dc,generation,screenTiles_[index]);
		},[this](HRESULT result) {
			content_.NotifyLayerDrawEnded(result);
			if (FAILED(result) && result != D2DERR_RECREATE_TARGET && !IsGraphicsDeviceLostError(result))
				Inkeys::Fatal::RecordFailure(Inkeys::Fatal::FailureSlot::UiSelection);
		});
	}

	~ShapeEditorLayer()
	{
		presenter_.SceneTarget().inputRouter.Unregister(*this,input_);
		window_.SetControlNavigationHitTest(presenter_.SceneTarget().inputRouter.NavigationHitTest(presenter_.SceneTarget()));
		Inkeys::Fatal::ClearFailure(Inkeys::Fatal::FailureSlot::UiSelection);
		presenter_.SetLayerPainter({});
		if (hitGenerationProbe_) hitGenerationProbe_->store(0, std::memory_order_release);
	}

	std::optional<uint64_t> HitTest(PointF point, InputDeviceType, uint64_t revision) const override
	{
		if (!revision || revision != committedRevision_ || !committedSession_) return {};
		const auto hit = content_.Hit(Screen(point));
		if (!hit.occupied) return {};
		return !hit.button && (hit.body || hit.handle == draw3::shapes::EditHandleId::Center) ? Body : Control;
	}

	bool TryReserve(const RoutedContactEvent& down) override
	{
		return group_.Reserve(down,down.claim == Body,runtime_,committedSession_);
	}

	bool PreserveTrajectory(const RoutedContactEvent& down) const override
	{
		return (down.source == InputDeviceType::Touch && down.claim == Body) ||
			content_.PreservePointerTrajectory(Screen(down.client));
	}

	uint64_t HitStateKey() const override { return committedRevision_ ^ (committedSession_ * 1099511628211ull); }

	std::function<bool(POINT)> NavigationHitTest(uint64_t revision) const override
	{
		return committedSession_ && revision == committedRevision_ ? content_.CommittedHitTest(committedOrigin_) : std::function<bool(POINT)>{};
	}

	void Hover(std::optional<PointF> client, uint64_t) override
	{
		if (!group_.contacts.empty()) return;
		content_.Pointer(client ? WM_MOUSEMOVE : WM_MOUSELEAVE, client ? Screen(*client) : POINT{},
			false, content_.PresentedGeneration());
		if (content_.NeedsPresent())
		{
			auto& clock = presenter_.SceneTarget().upperLayers.Ensure(LayerKind::ShapeEditor).clock;
			clock.nextDue = 0.0;
			clock.active = true;
		}
	}

	void Deliver(const RoutedContactEvent& event) override
	{
		const auto it = group_.Find(event.id);
		if (it == group_.contacts.end() || it->ticket != event.ticket) return;
		const UINT message = event.phase == ContactPhase::Down ? WM_LBUTTONDOWN :
			event.phase == ContactPhase::Up ? WM_LBUTTONUP : WM_MOUSEMOVE;
		// 笔在画布上的控制点或主体上按下（不是浮条按钮 / 面板）：记下本接触，接触期间由触觉仲裁器播书写波形（实机 12-12）。
		if (event.phase == ContactPhase::Down && event.source == InputDeviceType::Pen)
		{
			const auto hit = content_.Hit(Screen(event.client));
			penCanvasDrag_ = !hit.button && (hit.handle || hit.body) ? std::optional<RoutedContactId>(event.id) : std::nullopt;
		}
		// 浮条按钮在绘制线程激活：绑定路由 Down 生成的本接触笔凭据；鼠标/手指/无凭据时接收者不发布。
		ClickFeedback feedback{&event.click, &publishClick_};
		Inkeys::UI::UI3::ActivationFeedbackScope feedbackScope({&feedback, &ClickActivated});
		// 捕获归属由路由冻结；接触轨迹的时间来自输入包，与原有预测器使用同一秒制。
		content_.Contact(message,Screen(event.client),event.id.contextId,event.id.contactId,
			event.source == InputDeviceType::Touch,event.source == InputDeviceType::Pen,
			static_cast<double>(event.qpc)/frequency_,true,content_.PresentedGeneration());
		if (event.phase == ContactPhase::Up) group_.End(event);
	}

	void SetHapticClickPublisher(std::function<bool(const Haptics::Click&)> publish) { publishClick_ = std::move(publish); }

	// 该笔接触仍由本层持有、且按下在画布控制点 / 主体上（触觉仲裁器据此播书写波形）。
	bool PenCanvasDragActive(const RoutedContactId& id) const
	{
		const auto same = [&](const RoutedContactId& other) {
			return other.contextId == id.contextId && other.contactId == id.contactId && other.generation == id.generation;
		};
		return penCanvasDrag_ && same(*penCanvasDrag_) &&
			std::any_of(group_.contacts.begin(), group_.contacts.end(), [&](const ShapeContactGroup::Member& c) { return same(c.id); });
	}

	void Cancel(const RoutedContactId& id) override
	{
		if (group_.Cancel(id)) content_.CancelPointer();
	}

	void Stage(const std::shared_ptr<const ShapeUiSnapshot>& snapshot, bool hide, double nowMs, Clock::time_point now = Clock::now())
	{
		const uint64_t session = !hide && snapshot && snapshot->object && !snapshot->drawingPreview ? snapshot->identity.session : 0;
		if (presenter_.HasPreparedLayerWork(LayerKind::ShapeEditor))
		{
			// 结束会话时已有的保底像素属于旧会话，不能再占用下一轮提交。
			if (!hide && (!stagedSession_ || stagedSession_ == session)) return;
			presenter_.CancelPreparedLayerWork(LayerKind::ShapeEditor);
		}
		auto& layer = presenter_.SceneTarget().upperLayers.Ensure(LayerKind::ShapeEditor);
		const auto generation = snapshot ? snapshot->identity.generation : 0;
		if (!hide && generation == stagedGeneration_ && !layer.clock.Due(nowMs))
		{
			layer.clock.active = true;
			return;
		}
		stagedGeneration_ = generation;
		stagedSession_ = session;
		layer.withdrawingHit = committedSession_ && committedSession_ != session;
		Update(snapshot, hide, now);
		if (Animating() || std::any_of(layer.tiles.begin(), layer.tiles.end(), [](const LayerTile& tile) { return tile.redraw; }))
			layer.clock.Submitted(nowMs, Inkeys::config.UI.FrameRate.load() == 30 ? 30 : 60);
		layer.clock.active = !hide && Animating();
	}

	void Update(const std::shared_ptr<const ShapeUiSnapshot>& snapshot, bool hide, Clock::time_point now)
	{
		auto& target = presenter_.SceneTarget();
		auto& layer = target.upperLayers.Ensure(LayerKind::ShapeEditor);
		if (hide)
		{
			layer.tiles.clear();
			return;
		}
		const POINT center{snapshot ? snapshot->canvasOriginX + LONG((snapshot->bounds.left+snapshot->bounds.right)/2) : 0,
			snapshot ? snapshot->canvasOriginY + LONG((snapshot->bounds.top+snapshot->bounds.bottom)/2) : 0};
		MONITORINFO monitor{sizeof(monitor)};
		GetMonitorInfoW(MonitorFromPoint(center,MONITOR_DEFAULTTONEAREST),&monitor);
		const RECT bar = BarObstacleOnScreen(presenter_);
		if (presenter_.Target().kind == TargetPresentationKind::OpaqueWindow) stagedWhiteboardBar_ = bar;
		// 白板窗口内的编辑器取白板主栏发布的光源，桌面取桌面主栏。
		content_.SetLightingDomain(presenter_.Target().kind == TargetPresentationKind::OpaqueWindow
			? Inkeys::UI::UI3::LightingDomain::Whiteboard : Inkeys::UI::UI3::LightingDomain::Desktop);
		content_.Configure(snapshot,monitor.rcWork,bar);
		DrawingCursorSample mouse;
		// 白板由层树决定悬停归属，避免主栏盖住形状时仍点亮下层。
		if (presenter_.Target().kind != TargetPresentationKind::OpaqueWindow &&
			window_.ReadMouseCursorSample(mouse) && mouse.sequence != hoverSequence_)
		{
			hoverSequence_ = mouse.sequence;
			if (group_.contacts.empty()) content_.Pointer(mouse.valid ? WM_MOUSEMOVE : WM_MOUSELEAVE,
				Screen({mouse.x,mouse.y}),false,content_.PresentedGeneration());
		}
		content_.Advance(now);
		if (!content_.Visible()) { layer.tiles.clear(); return; }
		const auto origin = target.transform.clientOriginOnScreen;
		auto bounds = content_.Bounds();
		OffsetRect(&bounds,-origin.x,-origin.y);
		RECT clip{};
		if (!IntersectRect(&clip,&bounds,&target.canvasViews.front().clipInTarget))
		{
			// 屏幕外既不分配纹理也不计入手动合成；未受理的变化留在管线里，回到屏幕内时按块坐标变化整块。
			screenTiles_.clear();
			layer.tiles.clear();
			return;
		}
		RECT screen = clip;
		OffsetRect(&screen,origin.x,origin.y);
		// 块坐标变化（画布原点、块范围）走整块，不能当作空计划（§7.1 第 5 步第 5 条）。
		const bool moved = layer.tiles.empty() || origin.x != candidateOrigin_.x || origin.y != candidateOrigin_.y ||
			!EqualRect(&layer.tiles[0].bounds,&clip);
		const auto plan = content_.PlanFrame(screen,moved);
		if (!moved && !plan.pixels && !plan.hitChanged) return;
		candidateOrigin_ = origin;
		// 整个内容包络一块纹理（单块、动态容量）。包络已与画布裁剪相交，尺寸不超过画布后备缓冲，也就不超过设备最大纹理边长。
		if (layer.tiles.empty()) layer.tiles.emplace_back();
		auto& tile = layer.tiles[0];
		tile.bounds = clip;
		tile.capacityPolicy = Layers::CapacityPolicy::Dynamic;
		screenTiles_.assign(1,screen);
		if (plan.pixels)
		{
			// 管线计划（屏幕像素）换成块局部：整块或局部损伤；未光栅的旧请求被这份更大的计划覆盖。
			tile.partial = !plan.full;
			tile.damage = {};
			if (tile.partial)
			{
				RECT local = plan.present;
				OffsetRect(&local,-screen.left,-screen.top);
				const RECT extent{0,0,clip.right-clip.left,clip.bottom-clip.top};
				IntersectRect(&tile.damage,&local,&extent);
			}
			tile.redraw = !tile.partial || !IsRectEmpty(&tile.damage) || tile.redraw;
		}
		// 无像素计划已在 PlanFrame 受理；命中变化借命中版本让块提交一次（不光栅），SyncCommitted 随之提交命中。
		else if (plan.hitChanged) ++tile.mainBarHitVersion;
	}

	void SyncCommitted()
	{
		const auto& committed = presenter_.SceneTarget().upperLayers.Committed(LayerKind::ShapeEditor);
		if (committedRevision_ == committed.revision) return;
		committedRevision_ = committed.revision;
		const bool visible = !committed.tiles.empty() && committed.tiles.front().visible;
		committedSession_ = visible ? stagedSession_ : 0;
		committedOrigin_ = candidateOrigin_;
		// 退场动画还有像素，但已关闭的会话不能再截走下一次 Down。
		content_.CommitPresented(visible);
		window_.SetControlNavigationHitTest(presenter_.SceneTarget().inputRouter.NavigationHitTest(presenter_.SceneTarget()));
		if (hitGenerationProbe_) hitGenerationProbe_->store(committedSession_ ? stagedGeneration_ : 0, std::memory_order_release);
		if (visible) Inkeys::Fatal::RecordSuccess(Inkeys::Fatal::FailureSlot::UiSelection);
		else Inkeys::Fatal::ClearFailure(Inkeys::Fatal::FailureSlot::UiSelection);
	}

	bool WhiteboardBarMoved() const
	{
		if (presenter_.Target().kind != TargetPresentationKind::OpaqueWindow) return false;
		const RECT bar = BarObstacleOnScreen(presenter_);
		return !EqualRect(&bar, &stagedWhiteboardBar_);
	}
	uint64_t StagedGeneration() const noexcept { return stagedGeneration_; }
	bool Animating() const { return content_.AnimationActive(); }
	bool Visible() const { return content_.Visible(); }
	bool OnCurrentPage() const { return SameCanvasContent(page_,presenter_.SceneTarget().canvasViews.front().content.identity); }
	Clock::time_point TickInput(Clock::time_point now)
	{
		return (std::min)(content_.TickPrediction(now),content_.TickToolbarIdle(now));
	}
static RECT BarObstacleOnScreen(TransparentPresentationController& presenter)
	{
		if (presenter.Target().kind == TargetPresentationKind::OpaqueWindow)
		{
			const auto& target = presenter.SceneTarget();
			return target.upperLayers.CommittedWhiteboardBarOnScreen(target.transform.clientOriginOnScreen);
		}
		RECT bar{};
		if (const HWND hwnd = Inkeys::Window::GetService().Handle(Inkeys::Window::WindowRole::Bar))
			GetWindowRect(hwnd, &bar);
		return bar;
	}
private:
	struct ClickFeedback
	{
		const Haptics::Click* click;
		const std::function<bool(const Haptics::Click&)>* publish;
	};
	static void ClickActivated(void* opaque) noexcept
	{
		const auto& feedback = *static_cast<const ClickFeedback*>(opaque);
		const auto& source = *feedback.click;
		const bool valid = source && Inkeys::UI::Bar::Haptics::Activate(source, GetTickCount64());
		const bool accepted = valid && *feedback.publish && (*feedback.publish)(source);
		HapticDiagnostics::Log("shape_editor_click", "accepted=%d pointer=%u reason=%s", accepted,
			source ? source->pointerId : 0, !source ? "no_pen_session" : !valid ? "invalid_source" : accepted ? "queued" : "host_rejected");
	}
	POINT Screen(PointF p) const noexcept
	{
		return {committedOrigin_.x+static_cast<LONG>(std::lround(p.x)),committedOrigin_.y+static_cast<LONG>(std::lround(p.y))};
	}
	static constexpr uint64_t Body = 2, Control = 1;
	TransparentPresentationController& presenter_;
	ContactInputCoordinator& input_;
	WindowController& window_;
	const ShapeUiRuntime& runtime_;
	int64_t frequency_;
	CanvasContentIdentity page_;
	std::atomic<uint64_t>* hitGenerationProbe_;
	std::function<bool(const Haptics::Click&)> publishClick_;
	Inkeys::UI::Bar::ShapeEditorSurface content_;
	ShapeContactGroup group_;
	std::optional<RoutedContactId> penCanvasDrag_;
	std::vector<RECT> screenTiles_;
	POINT candidateOrigin_{}, committedOrigin_{};
	RECT stagedWhiteboardBar_{};
	uint64_t stagedGeneration_ = 0, committedRevision_ = 0, hoverSequence_ = 0;
	uint64_t stagedSession_ = 0, committedSession_ = 0;
};
