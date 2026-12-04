	// 迁移前的 backbuffer 画法，只供像素隔离与平移对照用例使用。
		template <class DrawDebugMarkers>
		void DrawReferenceFrameOverlays(InkRenderer& renderer, const FrameOverlaySet& overlays,
			std::span<const LaserTipVisual> laserTips, std::span<const DrawingCursorVisual> cursors,
			float dpiScale, DrawDebugMarkers&& drawDebugMarkers)
		{
			for (const FrameOverlay& overlay : overlays.Items())
			{
				if (!overlay.redraw) continue;
				switch (overlay.kind)
				{
				case FrameOverlayKind::LaserTip:
					// 一个列表项覆盖全部激光笔尖（主指针与各触摸激光），范围是它们的并集。
					for (const LaserTipVisual& visual : laserTips)
					{
						ConfigureLaserRendererStyle(renderer, visual.visualStyle, dpiScale);
						renderer.DrawLaserDots(std::span<const LaserDot>(&visual.dot, 1));
					}
					break;
				case FrameOverlayKind::DrawingCursor:
					if (overlay.payloadIndex < cursors.size())
						renderer.DrawTransientDrawingCursor(cursors[overlay.payloadIndex]);
					break;
				case FrameOverlayKind::DebugMarker:
					drawDebugMarkers();
					break;
				}
			}
		}

	int RunPanScrollTest(bool withSwapChain) noexcept
	{
		try
		{
			using Microsoft::WRL::ComPtr;
			const auto require = [](bool condition, const char* message)
			{
				if (!condition) throw std::runtime_error(message);
			};
			require(CheckDCompScrollReceiptRules(), "presenter receipt transitions");
			constexpr int width = 704, height = 384;
			const RECT bounds{ 0, 0, width, height };
			DCompScrollReceipt receipt;
			receipt.RecreateSurface();
			receipt.Presented(S_OK);
			PanPresentedFrame anchor;
			anchor.identity.surface = receipt.surfaceGeneration;
			anchor.sequence = receipt.sequence;
			PanPresentedFrame next = anchor;
			next.viewport.x = 13;
			const auto planFor = [&](const PanPresentedFrame& nextFrame)
			{
				DCompScrollRect scroll{};
				DirtyRegion dirty;
				return PlanPanPresentation(anchor, nextFrame, receipt, true, width, height, scroll, dirty);
			};
			require(planFor(next) == PanPresentPlan::Scroll && planFor(anchor) == PanPresentPlan::Dirty,
				"same identity translation and zero offset");
			const auto changesIdentity = [&](auto update)
			{
				PanPresentedFrame changed = next;
				update(changed);
				require(planFor(changed) == PanPresentPlan::Full, "generation or transform change must redraw");
			};
			changesIdentity([](auto& f) { ++f.identity.surface; });
			changesIdentity([](auto& f) { ++f.identity.raster.pipelineGeneration; });
			changesIdentity([](auto& f) { ++f.identity.scene; });
			changesIdentity([](auto& f) { ++f.identity.outputRevision; });
			changesIdentity([](auto& f) { f.identity.output = TransparentOutputTarget::SelectionUlw; });
			changesIdentity([](auto& f) { ++f.identity.displayGeneration; });
			changesIdentity([](auto& f) { ++f.identity.displayRevision; });
			changesIdentity([](auto& f) { f.identity.dpiScale = 1.5f; });
			changesIdentity([](auto& f) { f.viewport.scale = 2.0f; });
			changesIdentity([](auto& f) { f.viewport.x = 1.5f; });
			changesIdentity([](auto& f) { f.viewport.x = static_cast<float>(width); });
			const InkGuid other(std::array<uint8_t, 16>{ 1 });
			changesIdentity([&](auto& f) { f.identity.page = other; });
			changesIdentity([&](auto& f) { f.identity.workspace = other; });
			const auto originalSequence = receipt.sequence;
			receipt.Presented(DXGI_STATUS_OCCLUDED);
			require(!receipt.valid && receipt.sequence == originalSequence && planFor(next) == PanPresentPlan::Full,
				"occluded frame invalidates anchor");
			receipt.Presented(S_OK);
			require(planFor(next) == PanPresentPlan::Full, "untracked submission invalidates previous sequence");
			receipt.RecreateSurface();
			require(!receipt.valid && receipt.surfaceGeneration != anchor.identity.surface, "recreated surface");

			ComPtr<ID3D11Device> device;
			ComPtr<ID3D11DeviceContext> context;
			D3D_DRIVER_TYPE driver = withSwapChain ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP;
			const auto createDevice = [&]()
			{
				return D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
					D3D11_SDK_VERSION, device.ReleaseAndGetAddressOf(), nullptr, context.ReleaseAndGetAddressOf());
			};
			HRESULT created = createDevice();
			if (FAILED(created) && driver == D3D_DRIVER_TYPE_HARDWARE)
			{
				driver = D3D_DRIVER_TYPE_WARP;
				created = createDevice();
			}
			require(SUCCEEDED(created), "create D3D11 device");
			InkRenderer renderer;
			require(renderer.Init(device.Get(), context.Get(), nullptr, width, height, driver, true), "offscreen renderer");
			require(renderer.EnsureLaserResources(width, height), "laser resources");
			renderer.SetLaserParticleLimit(LaserParticleLimit::Low);
			renderer.PrepareLaserParticles();
			require(renderer.EnsureDebugOverlayResources(8, 8, 8, 8, 1), "debug plate and label");
			std::array<std::uint32_t, 64> label;
			label.fill(0xff10e050u);
			require(renderer.UploadDebugLabel(0, label.data(), 8, 8, 8) &&
				renderer.UploadDebugPlate(label.data(), 8, 8, 8), "upload debug plate and label");

			// 各角颜色不同，可检出滚动时占位的 UV 相位或方向错误。
			const std::array<std::uint32_t, 4> overviewPixels{ 0xff3080e0u, 0xffe01070u, 0xff103040u, 0xff7030a0u };
			D3D11_TEXTURE2D_DESC thumbnail{};
			thumbnail.Width = thumbnail.Height = 2;
			thumbnail.MipLevels = thumbnail.ArraySize = thumbnail.SampleDesc.Count = 1;
			thumbnail.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			thumbnail.Usage = D3D11_USAGE_IMMUTABLE;
			thumbnail.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			const D3D11_SUBRESOURCE_DATA thumbnailData{ overviewPixels.data(), 2 * sizeof(overviewPixels[0]), 0 };
			ComPtr<ID3D11Texture2D> texture;
			ComPtr<ID3D11ShaderResourceView> overview;
			require(SUCCEEDED(device->CreateTexture2D(&thumbnail, &thumbnailData, texture.GetAddressOf())) &&
				SUCCEEDED(device->CreateShaderResourceView(texture.Get(), nullptr, overview.GetAddressOf())), "overview SRV");
			D3D11_TEXTURE2D_DESC readback{};
			renderer.backBufferTexture->GetDesc(&readback);
			readback.Usage = D3D11_USAGE_STAGING;
			readback.BindFlags = readback.MiscFlags = 0;
			readback.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			ComPtr<ID3D11Texture2D> staging;
			require(SUCCEEDED(device->CreateTexture2D(&readback, nullptr, staging.GetAddressOf())), "readback");
			const auto read = [&]()
			{
				std::vector<std::uint32_t> pixels(width * height);
				context->OMSetRenderTargets(0, nullptr, nullptr);
				context->CopyResource(staging.Get(), renderer.backBufferTexture.Get());
				D3D11_MAPPED_SUBRESOURCE mapped{};
				require(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "map rendered frame");
				for (int y = 0; y < height; ++y)
					std::memcpy(pixels.data() + y * width, static_cast<const BYTE*>(mapped.pData) + y * mapped.RowPitch,
						width * sizeof(pixels[0]));
				context->Unmap(staging.Get(), 0);
				return pixels;
			};
			const auto upload = [&](ID3D11Texture2D* target, const std::vector<std::uint32_t>& pixels)
			{
				context->OMSetRenderTargets(0, nullptr, nullptr);
				context->UpdateSubresource(target, 0, nullptr, pixels.data(), width * sizeof(pixels[0]), 0);
			};
			struct MotionSample { int x, y; PanPresentPlan plan; };
			const std::array<MotionSample, 10> motion{{
				{ 0, 0, PanPresentPlan::Full }, { 11, 0, PanPresentPlan::Scroll },
				{ 22, 15, PanPresentPlan::Scroll }, { 4, 5, PanPresentPlan::Scroll },
				{ 1, -7, PanPresentPlan::Scroll }, { 11, -3, PanPresentPlan::Scroll },
				{ 18, -3, PanPresentPlan::Full }, { 18, -3, PanPresentPlan::Dirty },
				{ 800, -3, PanPresentPlan::Full }, { 806, 6, PanPresentPlan::Scroll }
			}};
			InkPage historyPage{ other };
			InkCanvas* historyCanvas = historyPage.GetOrCreateCanvas(kDefaultDeviceKey);
			InkHistoryGpuCache historyCache;
			require(historyCanvas && historyCache.Initialize(renderer), "initialize scroll undo fixture");
			CanvasPageRuntimeState runtime;
			InkStroke strokeToUndo({ StoredInkType::Pen, 0xb04593u, 1.0f, 0 }, { { 595, 320, 14 }, { 675, 320, 14 } });
			auto footprint = BuildStrokeTileFootprint(strokeToUndo);
			const auto index = historyCanvas->AppendStroke(std::move(strokeToUndo));
			const auto item = index && footprint ? runtime.history.AppendStroke(*index, std::move(*footprint)) : std::nullopt;
			require(item.has_value(), "append stroke in scroll overlap");
			runtime.beforeStates = { 1 };
			runtime.afterStates = { 2 };
			runtime.rasterState = 2;
			RecordRuntimeAppend(runtime, *item);
			EnsureOperationJournal(runtime);
			const auto historyTiles = runtime.history.Find(*item)->compositionTiles;
			const HistoryCanvasIdentity historyIdentity{ historyPage.PageGuid(), kDefaultDeviceKey };
			const InkHistoryRasterKey historyRaster{ kDefaultDeviceKey, 1.0f, DXGI_FORMAT_B8G8R8A8_UNORM, 1 };
			TileReadiness historyReadiness{ historyRaster };
			// 在 A 的真实隐藏底图上采集，后续滚动帧才绘制待撤回项。
			renderer.ClearRTV(renderer.layerL2RTV.Get(), kTransparentLayerClearColor);
			const auto ticket = historyCache.CapturePreimage({ historyIdentity, *item, historyRaster, 1, 2,
				PlanHotPreimageCapture(runtime.history.Find(*item)->undoTiles, {}, width, height) });
			require(ticket.status == HotPreimageCaptureStatus::Captured && historyCache.CommitPreimage(ticket.ticket),
				"seed hidden-state scroll ticket at viewport A");
			constexpr size_t undoStep = 4;
			std::vector<ScrollComparisonFrame> frames;
			std::vector<std::uint32_t> previous(width * height), l2(width * height);
			size_t partialScrolls = 0;
			const auto renderFrame = [&](size_t step, bool drawPattern)
			{
				const auto sample = motion[step];
				PanPresentedFrame frame;
				frame.identity.surface = receipt.surfaceGeneration;
				frame.viewport = { static_cast<float>(sample.x), static_cast<float>(sample.y), 1.0f };
				for (int y = 0; y < height; ++y)
					for (int x = 0; x < width; ++x)
					{
						const unsigned worldX = static_cast<unsigned>(x + sample.x), worldY = static_cast<unsigned>(y + sample.y);
						l2[y * width + x] = 0xb0000000u | ((worldX & 127) << 16) | ((worldY & 127) << 8) | ((worldX ^ worldY) & 127);
					}
				// 夹具逐帧重写底图，令两条接缝都穿过撤回项；物理上传独立于生产拆矩形函数。
				const POINT oldOrigin = renderer.L2Origin();
				renderer.AdvanceL2Origin(sample.x + 64 - oldOrigin.x, sample.y + 64 - oldOrigin.y);
				const POINT origin = renderer.L2Origin();
				std::vector<uint32_t> physical(l2.size());
				for (int y = 0; y < height; ++y)
					for (int x = 0; x < width; ++x)
						physical[((y + origin.y) % height) * width + (x + origin.x) % width] = l2[y * width + x];
				upload(renderer.layerL2Texture.Get(), physical);
				renderer.CopyResource(renderer.backBufferTexture.Get(), renderer.layerL2Texture.Get(), bounds);
				require(read() == l2, "full composition copy reads all four ring pieces");
				DirtyRegion dirty;
				if (!drawPattern)
				{
					require(historyCanvas->SetViewport(frame.viewport), "set scroll undo viewport");
					// 在合成基图的一块中重放真实历史；撤回帧仅从事务取得脏区。
					CompositionRestoreRequest replay{ historyIdentity, historyRaster, historyCanvas, &runtime.history,
						historyTiles, runtime.history.Items().size(), frame.viewport.x, frame.viewport.y, width, height };
					replay.readinessRestore = true;
					require(historyCache.RestoreComposition(replay).path != CompositionRestorePath::Failed, "replay scroll fixture");
					if (step == undoStep)
					{
						const RECT world = L2WorldViewport(frame.viewport, width, height);
						const RECT tile = L2ScreenRect(VisibleL2Tile(historyTiles.front(), world), world);
						require(renderer.MapL2Rect(tile).count == 4, "scroll undo tile crosses both seams");
						HistoryOperationDomains domains;
						require(ApplyMovingHistoryOperation(renderer, historyCache, historyReadiness, historyIdentity, historyRaster,
							*historyCanvas, runtime, false, width, height, dirty, [] { return InkRasterStateToken{ 3 }; }, nullptr, &domains),
							"undo on scrolling frame");
						require(domains.hot > 0 && !domains.cold && !domains.offscreen && !dirty.Empty() &&
							historyCache.Residency().hotEntries == 0, "scrolling undo pastes and settles its hot ticket");
						require(renderer.L2Origin().x == origin.x && renderer.L2Origin().y == origin.y, "scroll undo preserves ring");
					}
				}
				const auto screen = [&](RECT world)
				{
					OffsetRect(&world, -sample.x, -sample.y);
					return ClampRectToCanvas(world, width, height);
				};
				const RECT missing = screen({ step == 3 ? 290L : 302L, 64, 355, 100 });
				const RECT recovering = screen({ 338, 150, 384, 188 });
				if (!IsEmptyRect(missing)) frame.invalid.push_back(missing);
				if (step == 0) frame.invalid.push_back(recovering);
				std::vector<OverviewPlaceholderTile> fades;
				if (step == 1 || step == 2)
				{
					frame.fading.Add(recovering);
					fades.push_back({ recovering, step == 1 ? 0.25f : 0.75f });
				}
				PageOverviewView view;
				view.available = step < 4 || step >= 8;
				view.srv = overview.Get();
				view.width = view.height = 2;
				view.scale = 1.0f / 128;
				view.originX = 224;
				auto placeholder = MakeOverviewPlaceholderRequest(view, frame.viewport);
				placeholder.invalidRects = frame.invalid;
				placeholder.fading = fades;
				const auto pattern = ResolveWhiteboardPatternForFrame(drawPattern, { 0x123b32u, WhiteboardPattern::Dots },
					frame.viewport.x, frame.viewport.y, width, height, 1.0f);
				frame.whiteboardPatternActive = pattern.Enabled();
				// 屏幕叠加物交替出现在两处，旧位置随画布滚动后必须擦除。
				const LONG left = step % 2 == 0 ? 82 : 437;
				const float fx = static_cast<float>(left);
				LaserStrokeLayer stroke;
				stroke.id = 1;
				stroke.visualStyle = { 0xFF2020FFu, 5.0f };
				stroke.completedPoints = { { fx, 62, 3, 0 }, { fx + 28, 66, 3, 1 } };
				stroke.bounds = RectFromLaserPoints(stroke.completedPoints, 1.0f, width, height);
				std::vector<LaserStrokeLayer> layers{ stroke }, baked{ stroke };
				for (auto& dot : baked[0].completedPoints) dot.y += 18.0f;
				baked[0].bounds = RectFromLaserPoints(baked[0].completedPoints, 1.0f, width, height);
				renderer.ClearAllLaserCoverage();
				LaserCoverageMode mode = LaserCoverageMode::FullRedraw;
				RECT stable{}, bakedDirty{};
				require(BakeLaserStrokeLayers(baked, renderer, 1.0f, width, height, stable, bakedDirty, mode),
					"bake laser trail");
				const std::vector<LaserTipVisual> tips{ { { fx + 54, 64, 4, 1 }, stroke.visualStyle } };
				const std::array<LaserClickWaveVisual, 1> waves{ LaserClickWaveVisual{ fx + 82, 100, 7, 2, { 1, 0, 0 }, 1 } };
				renderer.ResetLaserParticles();
				LaserParticleSeed seed;
				seed.position[0] = fx + 12;
				seed.position[1] = 110;
				seed.color[0] = seed.color[3] = 1;
				seed.radius = 3;
				seed.lifetimeMilliseconds = 400;
				LaserParticleSeed driftSeed = seed;
				driftSeed.position[0] += 22.0f;
				driftSeed.kind = LaserParticleKind::Dissolve;
				const LaserDriftParticle drift{ PackLaserParticle(driftSeed, 0, 0), 1 };
				const auto born = renderer.StepLaserParticles(1000, 1000, std::span<const LaserParticleSeed>(&seed, 1),
					std::span<const LaserDriftParticle>(&drift, 1));
				require(born.trailAccepted && born.clearAccepted, "both laser particle passes have particles");
				renderer.StepLaserParticles(1030, 1000, {});
				const std::array<LaserParticleSeed, 2> seeds{ seed, driftSeed };
				const RECT particles = ConservativeLaserParticleBatchBounds(seeds).bounds;
				DrawingCursorVisual cursor;
				cursor.visible = true;
				cursor.x = fx + 80;
				cursor.y = 160;
				cursor.appearance.width = cursor.appearance.height = 18;
				cursor.appearance.green = cursor.appearance.fillAlpha = cursor.appearance.opacity = 1;
				const RECT markers{ left + 3, 185, left + 42, 209 }, plate{ left + 25, 228, left + 33, 236 };
				FrameOverlaySet frameOverlays;
				frameOverlays.Add({ FrameOverlayKind::LaserTip, RectFromLaserDots(tips, 1.0f, width, height), true });
				frameOverlays.Add({ FrameOverlayKind::DrawingCursor, DrawingCursorVisualBounds(cursor, width, height), true });
				frameOverlays.Add({ FrameOverlayKind::DebugMarker, markers, true, 0, false });
				renderer.SetDebugPlate(plate, true);
				const std::array<ShapePrimitive, 1> marker{ ShapePrimitive{ { fx + 6, 190, 1.5f, 0 }, { fx + 24, 200, 0, 0 } } };
				const auto writeWet = [&](const OperatorLayerResources& layer, LONG y)
				{
					renderer.ClearOperatorLayer(layer);
					const std::array<InkPoint, 2> points{ InkPoint{ fx, static_cast<float>(y), 3, 0 },
						InkPoint{ fx + 22, static_cast<float>(y), 3, 1 } };
					renderer.SetOperatorTarget(layer, { left - 6, y - 6, left + 29, y + 6 });
					require(renderer.DrawStroke(points, { 0, 1, 0, 1 }) == 0, "wet operator stroke");
				};
				writeWet(renderer.layerL0, 268);
				writeWet(renderer.layerL1, 282);
				RECT crumble{};
				if (step == 3)
				{
					crumble = { left + 50, 235, left + 69, 253 };
					require(renderer.CaptureCanvasClearSnapshot(), "capture shatter frame");
				}
				CollectPanOverlayBounds(frame.overlays, layers, stable, particles, waves, frameOverlays.Items(), plate, crumble, renderer.OperatorContentBounds(renderer.layerL0), renderer.OperatorContentBounds(renderer.layerL1));
				DCompScrollRect scroll{};
				const auto plan = PlanPanPresentation(anchor, frame, receipt, true, width, height, scroll, dirty);
				const auto expected = drawPattern && sample.plan == PanPresentPlan::Scroll ? PanPresentPlan::Full : sample.plan;
				require(plan == expected, "unexpected motion frame plan");
				if (plan == PanPresentPlan::Full) dirty.Add(bounds);
				else if (plan == PanPresentPlan::Dirty)
				{
					// 零位移仍有光标和粒子移动，沿用普通帧的新旧范围。
					dirty.Add(anchor.overlays);
					dirty.Add(frame.overlays);
				}
				dirty.ClipTo(width, height);
				dirty.Normalize(kCompositeDirtyCost);
				if (plan == PanPresentPlan::Scroll && dirty.Area() < static_cast<long long>(width) * height) ++partialScrolls;
				const auto compose = [&](std::span<const RECT> rects, RECT combined, bool reference)
				{
					if (reference)
					{
						for (const auto& rect : rects)
							renderer.CopyResource(renderer.backBufferTexture.Get(), renderer.layerL2Texture.Get(), rect);
						for (const auto& rect : rects)
							require(renderer.CompositeOverviewPlaceholder(placeholder, rect), "compose placeholder");
						require(renderer.ApplyActiveOperatorLayers(renderer.backBufferRTV.Get(), rects, OperatorLayerMergeMode::CoverageUnion),
							"compose wet layers");
					}
					else require(renderer.ResolveInkRegions(rects, false, &placeholder), "resolve scrolling ink regions");
					for (const auto& rect : rects) require(renderer.DrawDebugPlateUnder(rect), "compose debug plate");
					for (const auto& rect : rects) require(renderer.DrawWhiteboardPatternUnder(pattern, rect), "compose whiteboard pattern");
					if (!IsEmptyRect(crumble))
						require(renderer.ResolveCanvasClearSnapshot(renderer.backBufferRTV.Get(), crumble, MakeLaserDissolveFront()), "compose shatter");
					renderer.DrawLaserParticles();
					renderer.DrawLaserClickWaves(waves);
					for (const auto& rect : rects)
					{
						RECT visible{};
						if (IntersectRect(&visible, &stable, &rect))
							require(renderer.ResolveLaserCompositedColor(renderer.backBufferRTV.Get(), visible, 1.0f), "compose baked trail");
					}
					require(DrawLaserStrokeLayers(layers, renderer, renderer.backBufferRTV.Get(), combined, 1.0f, mode), "compose live laser");
					renderer.DrawLaserParticles(LaserParticlePass::OverBody);
					renderer.DrawLaserDots(std::span<const LaserDot>(&tips.front().dot, 1));
					renderer.DrawTransientDrawingCursor(cursor);
					require(renderer.DrawDebugMarkerShapes(marker, ShapePrimitiveKind::OutlineRectangle, { 1, 0, 0, 1 }, 0.0f) == 0,
						"compose debug marker");
					require(renderer.DrawDebugLabel(0, left + 32, 196, 8, 8), "compose debug label");
				};
				ScrollComparisonFrame result;
				result.full = plan == PanPresentPlan::Full;
				result.fail = step == 5;
				result.scrollRect = scroll.destination;
				result.offset = scroll.offset;
				result.dirty.assign(dirty.Rects().begin(), dirty.Rects().end());
				compose(std::span<const RECT>(&bounds, 1), bounds, true);
				result.pixels = read();
				if (!drawPattern && step == undoStep)
				{
					// 探针远离露边和叠加物，旧呈现平移过来仍有墨，本帧应完全透明。
					const int x = 635 - sample.x, y = 320 - sample.y;
					require(plan == PanPresentPlan::Scroll && result.pixels[y * width + x] == 0 &&
						previous[(y - scroll.offset.y) * width + x - scroll.offset.x] != 0, "undo changes scroll overlap");
				}
				if (step == 0)
				{
					const auto pixel = [&](LONG x, LONG y) { return static_cast<size_t>(y) * width + x; };
					require(result.pixels[pixel(left + 12, 62)] != l2[pixel(left + 12, 62)] &&
						result.pixels[pixel(left + 54, 64)] != l2[pixel(left + 54, 64)] &&
						result.pixels[pixel(left + 80, 160)] != l2[pixel(left + 80, 160)] &&
						result.pixels[pixel(left + 35, 198)] == label[0], "reference draws laser, tip, cursor and label");
				}

				constexpr std::uint32_t sentinel = 0x177533e9u;
				std::vector<std::uint32_t> base(width * height, sentinel);
				std::vector<bool> modified(base.size());
				for (const auto& r : result.dirty)
					for (LONG y = r.top; y < r.bottom; ++y)
						std::fill(modified.begin() + y * width + r.left, modified.begin() + y * width + r.right, true);
				if (plan == PanPresentPlan::Scroll)
				{
					for (const RECT& rect : frame.invalid)
						for (LONG y = rect.top; y < rect.bottom; ++y)
							require(std::all_of(modified.begin() + y * width + rect.left, modified.begin() + y * width + rect.right,
								[](bool pixelDirty) { return pixelDirty; }), "scroll must redraw the entire invalid region");
				}
				upload(renderer.backBufferTexture.Get(), base);
				compose(result.dirty, dirty.Bounds(), false);
				const auto poisoned = read();
				for (size_t i = 0; i < poisoned.size(); ++i)
					require(poisoned[i] == (modified[i] ? result.pixels[i] : sentinel), "dirty write or outside sentinel mismatch");

				if (plan == PanPresentPlan::Dirty) base = previous;
				if (plan == PanPresentPlan::Scroll)
				{
					const RECT r = scroll.destination;
					for (LONG y = r.top; y < r.bottom; ++y)
						std::copy_n(previous.data() + (y - scroll.offset.y) * width + r.left - scroll.offset.x,
							r.right - r.left, base.data() + y * width + r.left);
				}
				upload(renderer.backBufferTexture.Get(), base);
				compose(result.dirty, dirty.Bounds(), false);
				const auto actual = read();
				require(actual == result.pixels, "scroll-plus-dirty frame differs from full composition");
				receipt.Presented(result.fail ? E_FAIL : S_OK);
				if (receipt.valid)
				{
					previous = actual;
					frame.sequence = receipt.sequence;
					anchor = std::move(frame);
				}
				frames.push_back(std::move(result));
			};
			// 同一序列分别覆盖无图案时的局部滚动和 Draw3 后备图案的整帧回退。
			for (const bool drawPattern : { false, true })
			{
				anchor = {};
				for (size_t step = 0; step < motion.size(); ++step) renderFrame(step, drawPattern);
			}
			require(partialScrolls >= 2, "expected partial composites across multiple motion frames");
			if (withSwapChain) require(RunDCompScrollComparison(device.Get(), context.Get(), width, height, frames),
				"real hidden composition swap chains");

			// 先保留旧画法的像素参照，再验证生产光标块有相同实心像素，且不会污染画布与 L2。
			{
				D3D11_TEXTURE2D_DESC l2Desc{};
				renderer.layerL2Texture->GetDesc(&l2Desc);
				l2Desc.Usage = D3D11_USAGE_STAGING;
				l2Desc.BindFlags = l2Desc.MiscFlags = 0;
				l2Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
				ComPtr<ID3D11Texture2D> l2Staging;
				require(SUCCEEDED(device->CreateTexture2D(&l2Desc, nullptr, l2Staging.GetAddressOf())), "overlay isolation L2 staging");
				const auto readL2 = [&]()
				{
					std::vector<std::uint32_t> pixels(static_cast<size_t>(l2Desc.Width) * l2Desc.Height);
					context->OMSetRenderTargets(0, nullptr, nullptr);
					context->CopyResource(l2Staging.Get(), renderer.layerL2Texture.Get());
					D3D11_MAPPED_SUBRESOURCE mapped{};
					require(SUCCEEDED(context->Map(l2Staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "map L2");
					for (UINT y = 0; y < l2Desc.Height; ++y)
						std::memcpy(pixels.data() + static_cast<size_t>(y) * l2Desc.Width,
							static_cast<const BYTE*>(mapped.pData) + y * mapped.RowPitch, l2Desc.Width * sizeof(pixels[0]));
					context->Unmap(l2Staging.Get(), 0);
					return pixels;
				};
				renderer.ClearRTV(renderer.layerL2RTV.Get(), { 0.2f, 0.4f, 0.6f, 1.0f });
				renderer.CopyResource(renderer.backBufferTexture.Get(), renderer.layerL2Texture.Get(), bounds);
				const auto l2Before = readL2();
				const auto backBefore = read();
				DrawingCursorVisual isolationCursor;
				isolationCursor.visible = true;
				isolationCursor.x = 120;
				isolationCursor.y = 140;
				isolationCursor.appearance.width = isolationCursor.appearance.height = 24;
				isolationCursor.appearance.red = isolationCursor.appearance.fillAlpha = isolationCursor.appearance.opacity = 1;
				const std::array<DrawingCursorVisual, 1> isolationCursors{ isolationCursor };
				FrameOverlaySet isolationOverlays;
				isolationOverlays.Add({ FrameOverlayKind::LaserTip, RECT{}, true });
				isolationOverlays.Add({ FrameOverlayKind::DrawingCursor,
					DrawingCursorVisualBounds(isolationCursor, width, height), true });
				isolationOverlays.Add({ FrameOverlayKind::DebugMarker, RECT{}, true, 0, false });
				int markerCalls = 0;
				DrawReferenceFrameOverlays(renderer, isolationOverlays, std::span<const LaserTipVisual>{}, isolationCursors, 1.0f,
					[&] { ++markerCalls; });
				require(markerCalls == 1, "overlay entry draws debug markers once");
				require(readL2() == l2Before, "frame overlays never write L2");
				const auto reference = read();
				require(reference != backBefore, "reference frame overlays draw into the back buffer");
				upload(renderer.backBufferTexture.Get(), backBefore);
				const auto& overlay = isolationOverlays.Items()[1];
				const SIZE extent{overlay.bounds.right - overlay.bounds.left, overlay.bounds.bottom - overlay.bounds.top};
				D3D11_TEXTURE2D_DESC tileDesc{};
				tileDesc.Width = UINT(extent.cx);
				tileDesc.Height = UINT(extent.cy);
				tileDesc.MipLevels = tileDesc.ArraySize = tileDesc.SampleDesc.Count = 1;
				tileDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				tileDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
				ComPtr<ID3D11Texture2D> tile;
				require(SUCCEEDED(device->CreateTexture2D(&tileDesc, nullptr, tile.GetAddressOf())), "create isolation cursor tile");
				const auto content = LocalCursorTile(overlay, {}, isolationCursors, {});
				require(SUCCEEDED(renderer.DrawCursorTile(tile.Get(), 0, {}, extent, extent,
					[&] { return PaintCursorTile(renderer, content); })), "paint isolated cursor from frame description");
				require(readL2() == l2Before && read() == backBefore, "cursor layer leaves both L2 and canvas unchanged");
				context->CopySubresourceRegion(staging.Get(), 0, overlay.bounds.left, overlay.bounds.top, 0, tile.Get(), 0, nullptr);
				D3D11_MAPPED_SUBRESOURCE mapped{};
				require(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "map isolated cursor");
				const auto* row = reinterpret_cast<const std::uint32_t*>(static_cast<const BYTE*>(mapped.pData) + 140 * mapped.RowPitch);
				const auto center = row[120];
				context->Unmap(staging.Get(), 0);
				require(center == reference[140 * width + 120] && center != backBefore[140 * width + 120],
					"visible cursor pixel moved from the canvas to its tile");
			}
			return 0;
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr, "[PanScroll] %s\n", error.what());
			return 1;
		}
	}
