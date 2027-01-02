#pragma once

#include "Draw3.PresentationLayers.h"
#include <d2d1_1.h>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>

namespace Inkeys::Drawing::Draw3
{
	namespace Haptics { struct ClickSource; }
	struct WhiteboardControlsTestProbe;
	// 仅绘制线程访问。保留期从稳定批次受理开始，预绘、检查与提交共用本批决定。
	struct WhiteboardBarCapacity
	{
		SIZE accepted{}, required{};
		std::optional<double> deadline;
		bool due = false, candidateChanged = false;

		void Prepare(double nowMs) noexcept;
		void Apply(Layers::LayerTile& bar, bool layoutChanged = false, bool scaleChanged = false) noexcept;
		void Accept(const Layers::LayerTile& bar, double nowMs) noexcept;
	};

	class WhiteboardControlsHost
	{
	public:
		explicit WhiteboardControlsHost(std::function<void()> wake);
		~WhiteboardControlsHost();
		void UpdateMouseLighting(std::optional<POINT> client);
		// 画布开始接触（笔、触摸或鼠标落笔）：点光按桌面同一规则熄灭，指针进入控件才恢复。
		void CanvasContactStarted();
		void RegisterInput(void* presentationTarget);
		bool UnregisterInput(void* presentationTarget, void* contactCoordinator);
		void ObserveRouteAvailability();
		int InstanceHit(POINT client) const;
		bool TestPagePoint(unsigned button, POINT& client) const;
		bool Freeze();
		bool Resume(std::uint64_t tx = 0);
		bool Unregister();
		void Invalidate();
		void Withdraw();
		bool Changed(SIZE client, double dpiScale, int currentPage, int totalPage, bool switching,
			std::uint32_t rgb, int pattern, bool unsaved, std::uint64_t generation) const;
		std::optional<double> CapacityDeadline() const noexcept;
		void Prepare(Layers::PresentationLayer&, SIZE client, double dpiScale, int currentPage, int totalPage,
			bool switching, std::uint32_t rgb, int pattern, bool unsaved, std::uint64_t generation, double nowMs, POINT clientOrigin = {});
		bool BeginBatch(Layers::PresentationLayer&, WhiteboardControlsTestProbe* probe = nullptr,
			std::chrono::steady_clock::time_point frameTime = std::chrono::steady_clock::now());
		void CopyAppearanceForTest(WhiteboardControlsTestProbe&) const;
		HRESULT Paint(std::size_t index, ID2D1DeviceContext*, std::uint64_t generation);
		void DrawEnded(std::size_t index, HRESULT result);
		void Accept(Layers::PresentationLayer&);
		void Discard(bool restage = true);
		void RequestDrawPanel(bool open);
		std::uint32_t PublishedPanelMask() const;
		// 图层序号随目标重建，交互命中序号随实例递增。两者只在同一整批提交时配对。
		std::uint64_t AcceptedHitVersion() const;
		std::uint64_t AcceptedLayerRevision() const;
		std::uint64_t VisibleHitVersion(const Layers::CommittedLayer& displayed) const;
		void SetPageActionsForTest(std::function<void()> previous, std::function<void()> next);
		unsigned TestSliderState() const;
		bool TestBarPoint(unsigned id, POINT& client) const;
		bool MenuVisible() const;
		void DismissPageMenu();
		void InvokePage(unsigned side, std::uint32_t button);
		// 插件界面服务：发布白板翻页的按钮，并执行排队中的点击。绘制线程每轮调用，没有插件使用时只做一次原子读。
		void RunPluginActions();
		void SetThemeAction(std::function<void(std::uint32_t,int,std::uint64_t,int)> theme);
		// 白板翻页在绘制线程激活时发布按钮震动；由所有者注入绘制线程可直接调用的发布入口（不经产品生命周期锁）。
		void SetHapticClickPublisher(std::function<bool(const std::shared_ptr<Haptics::ClickSource>&)> publish);
	private:
		struct State;
		std::unique_ptr<State> state_;
	};
}
