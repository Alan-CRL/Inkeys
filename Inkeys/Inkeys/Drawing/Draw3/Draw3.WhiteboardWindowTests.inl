	namespace
	{
		void RequireBoardTest(bool condition, const char* what)
		{
			if (!condition) throw std::runtime_error(what);
		}

		using BoardPixels = std::vector<std::uint32_t>;
		using BoardTexture = Microsoft::WRL::ComPtr<ID3D11Texture2D>;
		BoardTexture MakeBoardTexture(GraphicsDeviceResources& gpu, int width, int height, bool readback)
		{
			D3D11_TEXTURE2D_DESC desc{};
			desc.Width = width;
			desc.Height = height;
			desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
			desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			desc.Usage = readback ? D3D11_USAGE_STAGING : D3D11_USAGE_DEFAULT;
			desc.CPUAccessFlags = readback ? D3D11_CPU_ACCESS_READ : 0;
			desc.BindFlags = readback ? 0 : D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			BoardTexture result;
			RequireBoardTest(SUCCEEDED(gpu.device->CreateTexture2D(&desc, nullptr, result.GetAddressOf())), "create BGRA texture");
			return result;
		}

		BoardPixels ReadBoardPixels(GraphicsDeviceResources& gpu, ID3D11Texture2D* texture, ID3D11Texture2D* staging)
		{
			D3D11_TEXTURE2D_DESC desc{};
			staging->GetDesc(&desc);
			BoardPixels result(size_t(desc.Width) * desc.Height);
			gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
			gpu.context->CopyResource(staging, texture);
			D3D11_MAPPED_SUBRESOURCE map{};
			RequireBoardTest(SUCCEEDED(gpu.context->Map(staging, 0, D3D11_MAP_READ, 0, &map)), "map canvas readback");
			for (UINT y = 0; y < desc.Height; ++y)
				std::memcpy(result.data() + y * desc.Width, static_cast<const BYTE*>(map.pData) + y * map.RowPitch,
					desc.Width * sizeof(result[0]));
			gpu.context->Unmap(staging, 0);
			return result;
		}

		void WriteBoardBmp(const std::filesystem::path& path, const BoardPixels& pixels, int width, int height)
		{
			BITMAPINFOHEADER bitmap{};
			bitmap.biSize = sizeof(bitmap);
			bitmap.biWidth = width;
			bitmap.biHeight = -height;
			bitmap.biPlanes = 1;
			bitmap.biBitCount = 32;
			bitmap.biSizeImage = static_cast<DWORD>(pixels.size() * sizeof(pixels[0]));
			BITMAPFILEHEADER file{};
			file.bfType = 0x4d42;
			file.bfOffBits = sizeof(file) + sizeof(bitmap);
			file.bfSize = file.bfOffBits + bitmap.biSizeImage;
			std::ofstream stream(path, std::ios::binary);
			stream.write(reinterpret_cast<const char*>(&file), sizeof(file));
			stream.write(reinterpret_cast<const char*>(&bitmap), sizeof(bitmap));
			stream.write(reinterpret_cast<const char*>(pixels.data()), bitmap.biSizeImage);
			stream.close();
			RequireBoardTest(static_cast<bool>(stream), "save screenshot");
		}

		void CaptureBoardThemes(GraphicsDeviceResources& gpu, InkRenderer& renderer, const RECT& full,
			const std::filesystem::path& directory)
		{
			const int width = full.right, height = full.bottom;
			const std::span<const RECT> region(&full, 1);
			const auto staging = MakeBoardTexture(gpu, width, height, true);
			for (const float dpi : { 1.0f, 1.5f, 2.0f })
				for (const std::uint32_t rgb : { 0x123B32u, 0xF5F1E6u })
					for (const auto pattern : { WhiteboardPattern::Blank, WhiteboardPattern::Dots, WhiteboardPattern::Grid })
					{
						WhiteboardBackground background;
						background.SetTheme({ rgb, pattern });
						renderer.ClearRTV(renderer.backBufferRTV.Get(), kTransparentLayerClearColor);
						RequireBoardTest(renderer.DrawBackgroundStackUnder(background.Stack(), InkViewport{}, dpi, region),
							"render theme preview");
						const auto image = ReadBoardPixels(gpu, renderer.backBufferTexture.Get(), staging.Get());
						const auto name = std::string(rgb == 0x123B32u ? "dark-" : "light-") +
							(pattern == WhiteboardPattern::Blank ? "blank-" : pattern == WhiteboardPattern::Dots ? "dots-" : "grid-") +
							std::to_string(static_cast<int>(dpi * 100));
						WriteBoardBmp(directory / (name + ".bmp"), image, width, height);
						const std::uint32_t solid = 0xff000000u | rgb;
					std::size_t textured = 0, solidPixels = 0;
						for (size_t i = 0; i < image.size(); ++i)
						{
							if (image[i] != solid) ++textured;
							else ++solidPixels;
						}
						RequireBoardTest(solidPixels && ((pattern == WhiteboardPattern::Blank) == (textured == 0)), "solid and textured preview");
					}
		}

		void ExerciseMovingColdPages(GraphicsDeviceResources& gpu, TransparentPresentationController& session,
			InkRenderer& renderer, int width, int height)
		{
			using namespace draw3::uink;
			using Rig = CanvasPanProbeRig;
			auto rig = std::make_unique<Rig>();
			rig->Frame(0);
			std::vector<InkViewport> poses{ rig->Canvas(0)->Viewport() };
			RequireBoardTest(rig->Down(Rig::kMouseTablet, 1, InputDeviceType::MouseLeft, 100, 100, 4), "publish pan down");
			rig->Frame(4);
			for (int n = 1; n <= 3; ++n)
			{
				RequireBoardTest(rig->Move(Rig::kMouseTablet, 1, 100 + n * 30, 100, 4 + n * 10), "publish drag motion");
				rig->Frame(5 + n * 10);
				poses.push_back(rig->Canvas(0)->Viewport());
			}
			RequireBoardTest(poses.front().x != poses.back().x && rig->pan.HasContacts(), "drag moves whiteboard canvas");
			RequireBoardTest(rig->Up(Rig::kMouseTablet, 1, 190, 100, 36), "release moving contact");
			rig->Frame(37);
			RequireBoardTest(rig->pan.Phase() == CanvasPanPhase::Coasting, "release enters inertia");
			rig->Frame(53);
			poses.push_back(rig->Canvas(0)->Viewport());
			RequireBoardTest(poses.back().x != poses[3].x, "inertia changes canvas viewport after release");
			// 使用注入的 QPC 走完曲线；连取两个 Idle 帧确认量化视口已稳定。
			double timeMs = 53;
			while (rig->pan.Phase() != CanvasPanPhase::Idle && timeMs < 60000) rig->Frame(timeMs += 16);
			poses.push_back(rig->Canvas(0)->Viewport());
			rig->Frame(timeMs + 16);
			RequireBoardTest(rig->pan.Phase() == CanvasPanPhase::Idle && poses.back().x == rig->IntegerViewportX() &&
				poses.back().y == rig->IntegerViewportY(), "inertia settles on the final viewport");
			RequireBoardTest(TryAppendBlankPage(rig->document) == 1, "add cold page slot");

			const RECT full{0, 0, width, height};
			const std::span<const RECT> all(&full, 1);
			auto staging = MakeBoardTexture(gpu, width, height, true);
			InkHistoryGpuCache cache;
			RequireBoardTest(cache.Initialize(renderer), "initialize history tile replay");
			const auto workspace = CreateUInkGuid();
			RequireBoardTest(workspace.has_value(), "create workspace identity");
			Draw3UInkV11PageContext context;
			context.workspaceGuid = workspace;
			context.workspaceType = 1;
			InkRasterStateToken token = 1;
			for (unsigned index = 0; index < 2; ++index)
			{
				Draw3UInkCanvasSnapshot saved;
				saved.pageGuid = UInkGuid(rig->document.PageAt(index)->PageGuid().Bytes());
				saved.pageIndex = saved.pageNumber = index;
				saved.background = Draw3UInkBackground{index ? 0xf5f1e6u : 0x123b32u, static_cast<int>(WhiteboardPattern::Grid)};
				const InkViewport initial = index ? InkViewport{-17, 0, 1} : poses.front();
				saved.viewport = {initial.x, initial.y, 1};
				const auto markerX = [&](InkViewport view)
				{ return width / 2 + 36 * static_cast<int>(std::floor(view.x / 36.f)); };
				const std::vector<InkViewport> pagePoses = index ? std::vector<InkViewport>{initial} : poses;
				std::set<int> markers;
				for (const auto view : pagePoses) markers.insert(markerX(view));
				const float centerY = height * .5f;
				for (int x : markers)
				{
					Draw3UInkStrokeSnapshot stroke;
					stroke.style.fallbackRgb = index ? 0x305ae8u : 0xd14237u;
					stroke.undoId = static_cast<std::uint32_t>(saved.strokes.size());
					stroke.points = {{float(x - 3), centerY, 12}, {float(x + 3), centerY, 12}};
					saved.strokes.push_back(std::move(stroke));
				}
				// 从页记录导出、导入并物化真实 Canvas 与历史；新页使用其持久化的主题和视口。
				auto exported = ExportDraw3PageToUInkV11(saved, context);
				RequireBoardTest(exported.canvas.has_value(), "export cold page");
				auto imported = ImportUInkV11Page(*exported.canvas);
				RequireBoardTest(imported.page && imported.page->background, "import cold page theme");
				const auto theme = *imported.page->background;
				double footprintMs = 0;
				size_t splits = 0;
				auto cold = MaterializeWhiteboardPage(std::move(*imported.page), [&] { return ++token; }, footprintMs, splits);
				RequireBoardTest(cold && rig->document.ReplacePage(index, std::move(cold->first)), "install materialized whiteboard page");
				auto* canvas = rig->Canvas(index);
				const HistoryCanvasIdentity identity{ rig->document.PageAt(index)->PageGuid(), kDefaultDeviceKey };
				const InkHistoryRasterKey raster{ kDefaultDeviceKey, 1.f, DXGI_FORMAT_B8G8R8A8_UNORM, 1 };
				const auto& history = cold->second.history;
				WhiteboardBackground background;
				background.SetTheme({theme.rgb, static_cast<WhiteboardPattern>(theme.pattern)});
				RequireBoardTest(canvas && canvas->Viewport().x == initial.x && !history.Items().empty(), "restore page viewport and ink history");
				for (auto pose : pagePoses)
				{
					RequireBoardTest(canvas->SetViewport(pose), "apply sampled navigation viewport");
					const auto view = canvas->Viewport();
					const auto tiles = CollectVisibleCompositionTiles(history, view, width, height);
					const int x = markerX(view) - static_cast<int>(view.x), y = height / 2;
					for (bool placeholder : {true, false})
					{
						renderer.ClearRTV(renderer.layerL2RTV.Get(), kTransparentLayerClearColor);
						renderer.ClearOperatorLayer(renderer.layerL0);
						renderer.ClearOperatorLayer(renderer.layerL1);
						OverviewPlaceholderRequest under{};
						if (placeholder)
						{
							const auto ov = cache.EnsurePageOverview(MakePageOverviewRequest(identity, *canvas, history, width, height));
							RequireBoardTest(ov.available, "cold page overview generated from restored ink");
							under = MakeOverviewPlaceholderRequest(ov, view);
							under.invalidRects = all;
						}
						else
						{
							CompositionRestoreRequest replay{identity, raster, canvas, &history, tiles, history.Items().size(),
								view.x, view.y, width, height};
							replay.readinessRestore = true;
							RequireBoardTest(!tiles.empty() && cache.RestoreComposition(replay).path != CompositionRestorePath::Failed,
								"restore visible cold ink tiles");
						}
						bool whole = true;
						BoardPixels pixels;
						RequireBoardTest(session.PrepareManualCanvas(false, whole) && session.DrawCanvas(true, [&]
						{
							if (!renderer.ResolveInkRegions(all, false, placeholder ? &under : nullptr) ||
								!renderer.DrawBackgroundStackUnder(background.Stack(), view, 1.5f, all)) return false;
							pixels = ReadBoardPixels(gpu, renderer.backBufferTexture.Get(), staging.Get());
							return true;
						}) && session.Present(full, true) && session.LastPresentWasSwapChainSuccess(), "present viewport and page together");
						const auto at = [&](int px, int py) { return pixels[py * width + px]; };
						const auto solid = 0xff000000u | theme.rgb;
						const auto marker = at(x, y);
						const int red = (marker >> 16) & 255, green = (marker >> 8) & 255, blue = marker & 255;
						RequireBoardTest(index ? blue > red : red > green, "correct page ink over the grid intersection");
						// 远离 1/8 概览的线性采样足迹，选择两条水平网格线之间的背景。
						const int backgroundY = y + 54;
						RequireBoardTest(at(x + 6, backgroundY) == solid && at(x, backgroundY) != solid &&
							at(x, y) != at(x, backgroundY) && at(x, y) != solid,
							"restored marker stays on same world grid line through drag, coast, settle and page flip");
					}
				}
			}
		}

		struct BoardSentinelOccluded {};

		void ExerciseBoardFrames(GraphicsDeviceResources& gpu, TransparentPresentationController& session,
			InkRenderer& renderer, int width, int height, bool composition, const std::filesystem::path* captureDirectory)
		{
			InkRenderer reference;
			RequireBoardTest(reference.Init(gpu.device.Get(), gpu.context.Get(), nullptr, width, height, gpu.driverType, true),
				"full redraw comparison renderer");
			const RECT full{ 0, 0, width, height };
			const std::span<const RECT> all(&full, 1);
			auto staging = MakeBoardTexture(gpu, width, height, true);
			auto overview = MakeBoardTexture(gpu, 1, 1, false);
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
			RequireBoardTest(SUCCEEDED(gpu.device->CreateShaderResourceView(overview.Get(), nullptr, srv.GetAddressOf())), "cold overview");
			if (captureDirectory) CaptureBoardThemes(gpu, reference, full, *captureDirectory);
			std::uint64_t revision = 0;
			// 与双链滚动自检同法，轮换回逻辑 buffer 0 后，按同帧标记核对整张真实呈现表面。
			constexpr std::uint32_t tagPrefix = 0xffbd0000u;
			const RECT tagRect{0, 0, 1, 1};
			struct SubmittedFrame
			{
				BoardPixels pixels;
				std::uint64_t revision;
				bool whole;
				DCompScrollRect scroll;
				bool seen = false;
			};
			std::vector<SubmittedFrame> submitted;
			const auto checkReturnedBuffer = [&]
			{
				const auto pixels = ReadBoardPixels(gpu, renderer.backBufferTexture.Get(), staging.Get());
				const auto tag = pixels.front();
				if (tag == (tagPrefix | 0xffffu)) return;
				const auto index = tag & 0xffffu;
				if ((tag & 0xffff0000u) != tagPrefix || index >= submitted.size())
				{
					std::fprintf(stderr, "[WhiteboardWindow] unknown returned tag=%08x after submit=%llu\n",
						tag, static_cast<unsigned long long>(revision));
					RequireBoardTest(false, "returned swap-chain frame identity");
				}
				auto& frame = submitted[index];
				if (pixels != frame.pixels)
				{
					const bool scrolled = !IsRectEmpty(&frame.scroll.destination);
					std::fprintf(stderr, "[WhiteboardWindow] submit=%llu tag=%08x frame=%s offset=(%ld,%ld)",
						static_cast<unsigned long long>(frame.revision), tag, scrolled ? "scroll" : frame.whole ? "full" : "dirty",
						frame.scroll.offset.x, frame.scroll.offset.y);
					if (scrolled)
					{
						const auto exposed = SubtractL2Rect(full, frame.scroll.destination);
						for (const auto& r : exposed.Rects())
							std::fprintf(stderr, " exposed=[%ld,%ld,%ld,%ld)", r.left, r.top, r.right, r.bottom);
					}
					else std::fputs(" exposed=none", stderr);
					RECT bounds{width, height, 0, 0};
					size_t changed = 0;
					for (LONG y = 0; y < height; ++y)
						for (LONG x = 0; x < width; ++x)
						{
							const size_t pos = size_t(y) * width + x;
							if (pixels[pos] == frame.pixels[pos]) continue;
							bounds.left = (std::min)(bounds.left, x);
							bounds.top = (std::min)(bounds.top, y);
							bounds.right = (std::max)(bounds.right, x + 1);
							bounds.bottom = (std::max)(bounds.bottom, y + 1);
							if (++changed <= 8)
								std::fprintf(stderr, "\n  (%ld,%ld) returned=%08x reference=%08x", x, y, pixels[pos], frame.pixels[pos]);
						}
					std::fprintf(stderr, "\n  different=%zu bbox=[%ld,%ld,%ld,%ld)\n", changed,
						bounds.left, bounds.top, bounds.right, bounds.bottom);
					RequireBoardTest(false, "returned swap-chain surface differs from full redraw");
				}
				frame.seen = true;
			};
			const auto writeTag = [&](std::uint32_t tag)
			{
				gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
				const D3D11_BOX box{0, 0, 0, 1, 1, 1};
				gpu.context->UpdateSubresource(renderer.backBufferTexture.Get(), 0, &box, &tag, 4, 0);
			};
			const auto submitSentinel = [&]
			{
				bool whole = true;
				RequireBoardTest(session.PrepareManualCanvas(false, whole) && session.DrawCanvas(true, [&]
				{
					renderer.ClearRTV(renderer.backBufferRTV.Get(), kTransparentLayerClearColor);
					writeTag(tagPrefix | 0xffffu);
					return true;
				}), "draw rotating-buffer sentinel");
				++revision;
				const auto before = session.CommittedPresentCount();
				const auto started = GetTickCount64();
				for (;;)
				{
					const bool accepted = session.Present(full, true, revision);
					const auto current = session.CommittedPresentCount();
					RequireBoardTest(session.LastPresentObservation().presentedContentRevision == revision,
						"sentinel receipt identifies submitted revision");
					if (current == before + 1)
					{
						RequireBoardTest(accepted && session.LastPresentWasSwapChainSuccess(),
							"sentinel received successful swap-chain receipt");
						break;
					}
					// 遮挡时等待 DXGI 可见性恢复。TEST 不递交帧，也不轮换已标记的缓冲。
					RequireBoardTest(current == before && session.LastEnvironmentFrameOccluded(),
						"initialize or drain rotating buffers");
					HRESULT visibility;
					do
					{
						if (GetTickCount64() - started >= 15000)
						{
							const HWND hwnd = session.Target().primary;
							std::fprintf(stderr, "[WhiteboardWindow] FAIL sentinel remained occluded route=%d size=%dx%d "
								"revision=%llu committed=%llu visible=%d iconic=%d elapsedMs=%llu\n",
								static_cast<int>(session.WhiteboardRouteResult()), width, height, revision, before,
								IsWindowVisible(hwnd), IsIconic(hwnd), GetTickCount64() - started);
							throw BoardSentinelOccluded{};
						}
						Sleep(1);
						visibility = session.SwapChain()->Present(0, DXGI_PRESENT_TEST);
					} while (visibility == DXGI_STATUS_OCCLUDED);
					RequireBoardTest(visibility == S_OK, "sentinel swap chain is visible for retry");
				}
			};
			for (int seed = 0; seed < 3; ++seed) submitSentinel();
			int plainScrolls = 0;
			for (const auto pattern : { WhiteboardPattern::Blank, WhiteboardPattern::Dots, WhiteboardPattern::Grid })
			{
				WhiteboardBackground background;
				background.SetTheme({ 0x123b32u, pattern });
				int scrolls = 0;
				for (const float edge : { 0.f, kInkCanvasViewportLimitDip, -kInkCanvasViewportLimitDip })
				{
					// 固定世界坐标的一笔，拖动、惯性及停稳时均与点阵使用同一处原点。
					// 冷翻页用不同的概览像素，避免前一页占位被误当作新页。
					const std::uint32_t texel = edge > 0 ? 0xff28a046 : edge < 0 ? 0xff7c4591 : 0xff204080;
					gpu.context->UpdateSubresource(overview.Get(), 0, nullptr, &texel, 4, 0);
					constexpr float dpi = 1.5f;
					const float base = edge;
					const float sign = edge < 0 ? -1.f : 1.f;
					PanPresentedFrame anchor{};
					int step = 0;
					for (const int delta : { 0, -13, -6, -3, -2, -2, -2, -2, -2 })
					{
						if (!submitted.empty()) checkReturnedBuffer();
						PanPresentedFrame frame{};
						frame.overlays.Add(tagRect);
						const int vertical = step == 1 ? 0 : delta;
						frame.viewport = { base + sign * delta, -base - sign * vertical, 1.f };
						frame.identity.surface = session.ScrollReceipt().surfaceGeneration;
						frame.identity.dpiScale = dpi;
						const int dx = static_cast<int>(base - frame.viewport.x);
						const int dy = static_cast<int>(-base - frame.viewport.y);
						const RECT cold{ 108 + dx, 70 + dy, 128 + dx, 89 + dy };
						OverviewPlaceholderRequest placeholder{};
						placeholder.overview = srv.Get();
						placeholder.coverage = cold;
						placeholder.invalidRects = std::span<const RECT>(&cold, 1);
						placeholder.uvOffsetX = placeholder.uvOffsetY = 0.5f;
						frame.invalid.push_back(cold);
						const RECT leftInk{20 + dx, 26 + dy, 50 + dx, 54 + dy};
						const RECT rightInk{65 + dx, 26 + dy, 95 + dx, 54 + dy};
						const auto drawOperators = [&](InkRenderer& target)
						{
							target.ClearRTV(target.layerL2RTV.Get(), kTransparentLayerClearColor);
							target.ClearOperatorLayer(target.layerL1);
							target.ClearOperatorLayer(target.layerL0);
							target.SetOperatorTarget(target.layerL1, leftInk);
							const std::array<HighlighterPrimitive, 1> leftLine{ HighlighterPrimitive{
								{ 27.f + dx, 39.f + dy }, { 44.f + dx, 39.f + dy }, { 3.f, 8.f } } };
							const std::array<HighlighterPrimitive, 1> rightLine{ HighlighterPrimitive{
								{ 70.f + dx, 39.f + dy }, { 89.f + dx, 39.f + dy }, { 3.f, 8.f } } };
							const float leftTint = step == 5 || step == 6 ? 0.25f : 1.f;
							const float rightTint = step == 6 || step == 7 ? 0.25f : 1.f;
							if (target.DrawHighlighterPrimitives(leftLine, DirectX::XMFLOAT4(1, leftTint, 0, 0.5f))) return false;
							target.SetOperatorTarget(target.layerL1, rightInk);
							if (target.DrawHighlighterPrimitives(rightLine, DirectX::XMFLOAT4(1, rightTint, 0, 0.5f))) return false;
							target.SetOperatorTarget(target.layerL0, leftInk);
							const std::array<InkPoint, 2> erase{ InkPoint{33.f + dx, 39.f + dy, 8, 0},
								InkPoint{35.f + dx, 39.f + dy, 8, 1} };
							return target.DrawStroke(erase, DirectX::XMFLOAT4(0, 0, 0, 1), StrokeShape::RoundCapsule, InkOperatorKind::Erase) == 0;
						};
						RequireBoardTest(drawOperators(renderer), "rasterize active ink operators");
						// 与产品相同，把实时算子的新旧边界纳入规划。奇数像素平移会改变笔缘的导数采样。
						CollectPanOverlayBounds(frame.overlays, {}, {}, {}, {}, {}, {}, {},
							renderer.OperatorContentBounds(renderer.layerL0), renderer.OperatorContentBounds(renderer.layerL1));
						DirtyRegion dirty;
						DCompScrollRect scroll{};
						const auto plan = step == 0 ? PanPresentPlan::Full : PlanPanPresentation(anchor, frame,
							session.ScrollReceipt(), session.CanPresentScroll(), width, height, scroll, dirty);
						const bool stationary = step >= 5;
						if (composition && step > 0 && !stationary)
							RequireBoardTest(plan == PanPresentPlan::Scroll, "integer viewport translation is scrollable at each limit");
						bool whole = plan == PanPresentPlan::Full && !stationary;
						if (stationary)
						{
							// 停稳后交错改变左右两块，要求两只 flip buffer 各自追齐上一轮的旧损伤。
							dirty.Add(step % 2 == 1 ? leftInk : rightInk);
							dirty.Add(tagRect);
						}
						RequireBoardTest(session.PrepareManualCanvas(false, whole), "prepare canvas");
						const auto draw = [&](InkRenderer& target, std::span<const RECT> regions)
						{
							return target.ResolveInkRegions(regions, true, &placeholder) &&
								target.DrawBackgroundStackUnder(background.Stack(), frame.viewport, dpi, regions);
						};
						dirty.ClipTo(width, height);
						dirty.Normalize(kCompositeDirtyCost);
						const auto regions = whole ? all : dirty.Rects();
						const auto tag = tagPrefix | static_cast<std::uint32_t>(submitted.size());
						RequireBoardTest(session.DrawCanvas(whole, [&]
						{
							if (!draw(renderer, regions)) return false;
							writeTag(tag);
							return true;
						}), "draw exposed canvas");
						DCompPresentDiagnostics diagnostics{};
						RequireBoardTest(session.Present(regions, whole, ++revision, plan == PanPresentPlan::Scroll && !whole ? &scroll : nullptr, &diagnostics) &&
							session.LastPresentWasSwapChainSuccess(), "whiteboard Present1");
						RequireBoardTest(diagnostics.scrolled == (composition && step > 0 && !stationary),
							"only DComp moving frames submit a scroll rectangle");
						if (diagnostics.scrolled) ++scrolls;
						RequireBoardTest(drawOperators(reference) && draw(reference, all), "full canvas reference");
						auto expected = ReadBoardPixels(gpu, reference.backBufferTexture.Get(), staging.Get());
						reference.ClearRTV(reference.backBufferRTV.Get(), kTransparentLayerClearColor);
						RequireBoardTest(reference.DrawBackgroundStackUnder(background.Stack(), frame.viewport, dpi, all), "background-only reference");
						const auto ground = ReadBoardPixels(gpu, reference.backBufferTexture.Get(), staging.Get());
						const auto index = [&](int x, int y) { return (y + dy) * width + x + dx; };
						RequireBoardTest(expected[index(34, 39)] == ground[index(34, 39)] &&
							expected[index(79, 39)] != ground[index(79, 39)] && expected[index(115, 79)] != ground[index(115, 79)] &&
							(expected[index(79, 39)] >> 24) == 255 && (expected[index(115, 79)] >> 24) == 255,
							"eraser exposes background; highlighter and cold overview remain over opaque background");
						// 独立读回合成前墨迹，按预乘公式核对荧光笔和半透明概览的颜色。
						RequireBoardTest(reference.ResolveInkRegions(all, true, &placeholder), "transparent resolved ink");
						const auto ink = ReadBoardPixels(gpu, reference.backBufferTexture.Get(), staging.Get());
						for (auto sample : { index(79, 39), index(115, 79) })
						{
							const int alpha = ink[sample] >> 24;
							RequireBoardTest(std::abs(alpha - 128) <= 1, "foreground half opacity");
							for (int shift = 0; shift < 24; shift += 8)
							{
								const int fg = (ink[sample] >> shift) & 255;
								const int bg = (ground[sample] >> shift) & 255;
								const int dst = (expected[sample] >> shift) & 255;
								RequireBoardTest(std::abs(dst - fg - (bg * (255 - alpha) + 127) / 255) <= 2,
									"ink and overview retain the expected background contribution");
							}
						}
						expected.front() = tag;
						submitted.push_back({std::move(expected), revision, whole, diagnostics.scrolled ? scroll : DCompScrollRect{}});
						++step;
						anchor = frame;
						anchor.sequence = session.ScrollReceipt().sequence;
					}
				}
				if (composition)
				{
					if (pattern == WhiteboardPattern::Blank) plainScrolls = scrolls;
					RequireBoardTest(plainScrolls > 0 && scrolls >= plainScrolls, "pattern retains DComp scroll frame ratio");
				}
			}
			if (session.WhiteboardRouteResult() == Targets::WhiteboardRoute::HwndFlip)
			{
				// 静止视口只提交新色块和帧号。每次从底色、全部色块和当前上层位置重画整幅参照。
				constexpr std::uint32_t baseColor = 0xff000000u, tileColor = 0xffff00ffu;
				const auto patch = [](int step) -> RECT { return {24 * step, 40, 24 * step + 8, 48}; };
				const auto color = [](int step) { return 0xff003080u + (static_cast<std::uint32_t>(step) << 16); };
				const auto paintRect = [&](BoardPixels& pixels, RECT rect, std::uint32_t bgra)
				{
					for (LONG y = rect.top; y < rect.bottom; ++y)
						std::fill_n(pixels.begin() + size_t(y) * width + rect.left, rect.right - rect.left, bgra);
				};
				auto& controls = session.SceneTarget().upperLayers.Ensure(LayerKind::Controls);
				session.SetLayerPainter([](LayerKind, size_t, ID2D1DeviceContext* dc, std::uint64_t)
				{
					dc->Clear(D2D1::ColorF(D2D1::ColorF::Magenta));
					return S_OK;
				});
				// 先用两张完整底图初始化两只缓冲，再在同一视口交替提交 R1、R2、R3。
				for (int frame = 0; frame < 8; ++frame)
				{
					const int step = (std::max)(0, frame - 1);
					checkReturnedBuffer();
					const RECT rect = patch(step);
					const auto tag = tagPrefix | static_cast<std::uint32_t>(submitted.size());
					BoardPixels expected(size_t(width) * height, baseColor);
					for (int i = 1; i <= step; ++i) paintRect(expected, patch(i), color(i));
					expected.front() = tag;
					// 后三帧移动同一块，让上一帧被遮住的画布更新在下一帧重新露出。
					if (step == 4) controls.tiles.push_back({rect});
					if (step >= 4) controls.tiles.front().bounds = rect;
					bool whole = step == 0;
					RequireBoardTest(session.PrepareManualCanvas(false, whole) && whole == (step == 0),
						"stationary flip keeps canvas updates partial");
					RequireBoardTest(session.DrawCanvas(whole, [&]
					{
						gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
						if (whole)
							gpu.context->UpdateSubresource(renderer.backBufferTexture.Get(), 0, nullptr,
								expected.data(), UINT(width) * 4, 0);
						else
						{
							const D3D11_BOX box{UINT(rect.left), UINT(rect.top), 0, UINT(rect.right), UINT(rect.bottom), 1};
							gpu.context->UpdateSubresource(renderer.backBufferTexture.Get(), 0, &box,
								expected.data() + size_t(rect.top) * width + rect.left, UINT(width) * 4, 0);
							writeTag(tag);
						}
						return true;
					}), "draw stationary flip canvas patch");
					const std::array dirty{rect, tagRect};
					DCompPresentDiagnostics diagnostics{};
					RequireBoardTest(session.Present(whole ? all : std::span<const RECT>(dirty), whole, ++revision, nullptr, &diagnostics)
						&& session.LastPresentWasSwapChainSuccess(), "submit stationary flip frame");
					if (step == 3)
					{
						// buffer 0 欠上一帧的 R2，本帧必须提交 R2、R3 及两帧共用的单像素帧号。
						RequireBoardTest(diagnostics.dirtyCount == 3 && diagnostics.dirtyArea == 129,
							"third flip patch includes prior buffer damage");
					}
					if (step >= 4) paintRect(expected, rect, tileColor);
					submitted.push_back({std::move(expected), revision, whole, {}});
				}
				controls.tiles.clear();
				session.SetLayerPainter({});
			}
			// 用整帧推进轮换，取回最后的提交；尾帧不参与像素参照。
			for (int tail = 0; tail < 3; ++tail)
			{
				checkReturnedBuffer();
				submitSentinel();
			}
			RequireBoardTest(std::all_of(submitted.begin(), submitted.end(), [](const auto& frame) { return frame.seen; }),
				"each submitted frame returns for pixel comparison");
		}
	}

	int RunWhiteboardWindowTest() noexcept
	{
		using Role = Inkeys::Window::WindowRole;
		using Route = Targets::WhiteboardRoute;
		try
		{
			// 此夹具没有桌面 UI 循环，先启动 S5c 的真实输入 worker，所有宿主注销后才结束。
			auto interaction = Inkeys::UI::UI3::CreateOffscreenInteractionWorker();
			RequireBoardTest(bool(interaction), "start input worker before creating whiteboard targets");
			if (RunWhiteboardWindowRollbackATest() != 0) return 1;
			GraphicsDeviceResources gpu;
			RequireBoardTest(InitializeGraphicsDevice(gpu), "initialize whiteboard graphics device");
			const auto native = ProbeWhiteboardRoute(gpu);
			const auto directory = std::filesystem::temp_directory_path() /
				(L"Inkeys-WhiteboardWindowTest-" + std::to_wstring(GetCurrentProcessId()));
			std::filesystem::create_directories(directory);
			std::fprintf(stderr, "[WhiteboardWindow] screenshots=%ls\n", directory.c_str());
			Inkeys::Window::WindowSpec board;
			board.role = Role::Whiteboard;
			board.title = L"Inkeys whiteboard presentation test";
			Inkeys::Window::Service windows;
			RequireBoardTest(windows.Start({ board }), "start whiteboard window service");
			bool capture = true;
			unsigned occludedRoutes = 0;
			for (const auto route : { Route::Composition, Route::HwndFlip, Route::Win7Sequential })
			{
				if ((route == Route::Composition && native != Route::Composition) ||
					(route == Route::HwndFlip && native == Route::Win7Sequential))
				{
					std::fprintf(stderr, "[WhiteboardWindow] SKIP route=%d unavailable on this platform\n", static_cast<int>(route));
					continue;
				}
				const bool composition = route == Route::Composition;
				const bool injectFailure = route == Route::HwndFlip && native == Route::Composition;
				auto window = windows.EnsureWhiteboardWindow({ composition || injectFailure });
				RequireBoardTest(window.has_value(), "create whiteboard HWND");
				const auto target = [&] { return EnvironmentTarget{ Bridge::Workspace::Whiteboard, window->hwnd, nullptr,
					TargetPresentationKind::OpaqueWindow, window->generation }; };
				TransparentPresentationOptions options;
				options.forceWhiteboardSequential = route == Route::Win7Sequential;
				options.failWhiteboardComposition = injectFailure;
				constexpr int width = 320, height = 192;
				if (injectFailure)
				{
					{
						InkRenderer rejectedRenderer;
						TransparentPresentationController rejected;
						RequireBoardTest(!rejected.Initialize(target(), gpu, rejectedRenderer, width, height, {}, options) &&
							rejected.WhiteboardRouteResult() == Route::RecreateWithoutRedirectionStyle,
							"injected DComp failure requests plain HWND");
					}
					const auto oldGeneration = window->generation;
					RequireBoardTest(windows.DestroyWhiteboardWindow() == Inkeys::Window::WhiteboardDestroyResult::Destroyed,
						"retire failed DComp HWND");
					window = windows.EnsureWhiteboardWindow();
					RequireBoardTest(window && window->generation > oldGeneration &&
						!(GetWindowLongPtrW(window->hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP), "fresh ordinary whiteboard HWND");
				}
				RequireBoardTest(windows.SetBounds(Role::Whiteboard, { 32, 32, 32 + width, 32 + height }) &&
					windows.Show(Role::Whiteboard), "show whiteboard test target");
				const char* name = composition ? "Composition" : route == Route::HwndFlip ? "HwndFlip" : "Win7Sequential";
				std::fprintf(stderr, "[WhiteboardWindow] BEGIN route=%s\n", name);
				InkRenderer renderer;
				TransparentPresentationController session;
				bool occluded = false;
				try
				{
					RequireBoardTest(session.Initialize(target(), gpu, renderer, width, height, {}, options) &&
						session.WhiteboardRouteResult() == route, "initialize expected opaque session");
					DXGI_SWAP_CHAIN_DESC1 desc{};
					RequireBoardTest(session.SwapChain() && SUCCEEDED(session.SwapChain()->GetDesc1(&desc)), "inspect actual swap chain");
					const bool sequential = route == Route::Win7Sequential;
					RequireBoardTest(desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM &&
						desc.SwapEffect == (sequential ? DXGI_SWAP_EFFECT_SEQUENTIAL : DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL) &&
						desc.BufferCount == (sequential ? 1u : 2u) &&
						desc.AlphaMode == (sequential ? DXGI_ALPHA_MODE_UNSPECIFIED : DXGI_ALPHA_MODE_IGNORE) &&
						desc.Scaling == (route == Route::HwndFlip ? DXGI_SCALING_NONE : DXGI_SCALING_STRETCH) &&
						(composition || !(desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)) &&
						!session.AuxiliaryReadbackPayloadBytes(), "opaque chain format, buffers, scaling and waitable contract");
					ExerciseBoardFrames(gpu, session, renderer, width, height, composition, capture ? &directory : nullptr);
					ExerciseMovingColdPages(gpu, session, renderer, width, height);
					capture = false;
					RequireBoardTest(windows.SetBounds(Role::Whiteboard, { 32, 32, 33 + width, 39 + height }) &&
						renderer.Resize(session.SwapChain(), width + 1, height + 7) && session.Resize(width + 1, height + 7), "resize presented whiteboard target");
					ExerciseBoardFrames(gpu, session, renderer, width + 1, height + 7, composition, nullptr);
					if (composition)
					{
						// 此时旧窗口仍在，失败的树应交回重建请求并保留旧代身份供事务退休。
						auto* previousChain = session.SwapChain();
						session.MarkRuntimeFailure(E_FAIL);
						RequireBoardTest(!session.RecoverFromRuntimeFailure() &&
							session.WhiteboardRouteResult() == Route::RecreateWithoutRedirectionStyle &&
							session.SwapChain() == previousChain && SameEnvironmentTarget(session.Target(), target()),
							"runtime composition failure preserves session and requests a new window");
					}
				}
				catch (const BoardSentinelOccluded&)
				{
					occluded = true;
					++occludedRoutes;
				}
				// 遮挡仍使整套测试失败。先退完回调和交换链再销毁窗口，以免影响下一条路线。
				RequireBoardTest(session.ReleaseSession(true) && !session.SwapChain() && !session.Target().primary,
					"retire whiteboard session before destroying its window");
				RequireBoardTest(windows.DestroyWhiteboardWindow() == Inkeys::Window::WhiteboardDestroyResult::Destroyed,
					"retire whiteboard window");
				std::fprintf(stderr, occluded ? "[WhiteboardWindow] RETIRED route=%s occluded=1\n" :
					"[WhiteboardWindow] PASS route=%s coldPages=1 resized=1\n", name);
			}
			return occludedRoutes ? 1 : 0;
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr, "[WhiteboardWindow] FAIL %s\n", error.what());
			return 1;
		}
		catch (...) { std::fputs("[WhiteboardWindow] FAIL unexpected exception\n", stderr); return 1; }
	}
