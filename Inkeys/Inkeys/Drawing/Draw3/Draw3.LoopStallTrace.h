#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

// 绘制循环慢窗口诊断：两次画布上屏之间的时间按段独占累计，只在慢窗口写一行日志。
// 纯 C++，不依赖 Windows 与日志模块；时钟由调用方注入（产品用 QPC 毫秒，测试用假时钟）。
namespace Inkeys::Drawing::Draw3::LoopStall
{
	enum class Section : std::uint8_t
	{
		Other, EnvPump, Ingress, Commands, ShapeActions, Recovery, Raster,
		LayerStage, LayerPrepare, LayerWait, Present, CanvasCompose, CanvasPresent, PresentObserver, LayerSubmit, CommitSync,
		IdleBudget, IdleMaintenance, IdlePostStop, IdleOverview, IdleResidency, IdleSave, IdleWait, ContactPacingWait,
		Count
	};
	inline constexpr std::size_t kSectionCount = static_cast<std::size_t>(Section::Count);
	inline constexpr std::array<const char*, kSectionCount> kSectionNames = {
		"other", "envPump", "ingress", "commands", "shapeActions", "recovery", "raster",
		"layerStage", "layerPrepare", "layerWait", "present", "canvasCompose", "canvasPresent", "presentObserver", "layerSubmit", "commitSync",
		"idleBudget", "idleMaintenance", "idlePostStop", "idleOverview", "idleResidency", "idleSave", "idleWait", "contactPacingWait" };

	// 超过该间隔且窗口内有书写、形状手势或新落笔时才报告。
	inline constexpr double kSlowWindowMs = 50.0;

	struct Extras
	{
		std::size_t maintenanceQueue = 0;
		std::size_t postStopPending = 0;
		std::size_t missingTiles = 0;
	};

	class Window
	{
	public:
		// 新窗口：清零累计。当前段属于调用栈而不属于窗口，保持不变。
		void Reset(double nowMs) noexcept
		{
			const Section current = current_;
			*this = {};
			current_ = current;
			startMs_ = markMs_ = nowMs;
		}

		// 独占计时：进入内层段时，[上次标记, now) 记给外层段；返回外层段供 Leave 恢复。
		Section Enter(Section section, double nowMs) noexcept
		{
			Credit(nowMs);
			const Section previous = current_;
			current_ = section;
			return previous;
		}

		// 结束本段：独占时间记给本段，单次耗时（含内层）用于最大值。
		void Leave(Section previous, double startMs, double nowMs) noexcept
		{
			Credit(nowMs);
			const std::size_t index = Index(current_);
			const double elapsed = nowMs > startMs ? nowMs - startMs : 0.0;
			++calls_[index];
			if (elapsed > maxMs_[index]) maxMs_[index] = elapsed;
			current_ = previous;
		}

		void NoteIteration() noexcept { ++iterations_; }
		void NoteInterest() noexcept { interest_ = true; }
		void NotePreview() noexcept { ++previews_; }

		// 新落笔：窗口此前无人关注时从落笔时刻重开，使首帧窗口正好覆盖“落笔→首次上屏”。
		void NoteDown(double nowMs) noexcept
		{
			if (!interest_) Reset(nowMs);
			interest_ = true;
			if (!firstFramePending_) downMs_ = nowMs;
			firstFramePending_ = true;
		}

		bool FirstFrameSlow(double nowMs) const noexcept
		{
			return firstFramePending_ && nowMs - downMs_ > kSlowWindowMs;
		}

		bool ShouldReport(double nowMs) const noexcept
		{
			return (interest_ && nowMs - startMs_ > kSlowWindowMs) || FirstFrameSlow(nowMs);
		}

		// 先把截至 now 的时间记给当前段，再格式化；只列出有时间或有调用的段。
		std::string Format(double nowMs, const Extras& extras)
		{
			Credit(nowMs);
			const bool firstFrame = FirstFrameSlow(nowMs);
			char head[256];
			int length = std::snprintf(head, sizeof(head),
				"[Draw3Diag][loop-stall] trigger=%s gapMs=%.1f downMs=%.1f iterations=%u previews=%u maintQueue=%zu postStop=%zu missing=%zu ms{",
				firstFrame ? "first-frame" : "present", nowMs - startMs_, firstFramePending_ ? nowMs - downMs_ : 0.0,
				iterations_, previews_, extras.maintenanceQueue, extras.postStopPending, extras.missingTiles);
			std::string line(head, length > 0 ? (std::min)(static_cast<std::size_t>(length), sizeof(head) - 1) : 0);
			bool first = true;
			for (std::size_t index = 0; index < kSectionCount; ++index)
			{
				if (totalMs_[index] < 0.05 && calls_[index] == 0) continue;
				char item[96];
				// 名称=独占累计/单次最大x次数；Other 没有调用次数。
				length = std::snprintf(item, sizeof(item), "%s%s=%.1f/%.1fx%u", first ? "" : " ",
					kSectionNames[index], totalMs_[index], maxMs_[index], calls_[index]);
				if (length > 0) line.append(item, (std::min)(static_cast<std::size_t>(length), sizeof(item) - 1));
				first = false;
			}
			line += '}';
			return line;
		}

		double TotalMs(Section section) const noexcept { return totalMs_[Index(section)]; }
		double MaxMs(Section section) const noexcept { return maxMs_[Index(section)]; }
		std::uint32_t Calls(Section section) const noexcept { return calls_[Index(section)]; }
		Section Current() const noexcept { return current_; }

	private:
		static constexpr std::size_t Index(Section section) noexcept { return static_cast<std::size_t>(section); }
		void Credit(double nowMs) noexcept
		{
			if (nowMs > markMs_) totalMs_[Index(current_)] += nowMs - markMs_;
			markMs_ = nowMs;
		}

		std::array<double, kSectionCount> totalMs_{};
		std::array<double, kSectionCount> maxMs_{};
		std::array<std::uint32_t, kSectionCount> calls_{};
		double startMs_ = 0.0, markMs_ = 0.0, downMs_ = 0.0;
		std::uint32_t iterations_ = 0, previews_ = 0;
		Section current_ = Section::Other;
		bool interest_ = false, firstFramePending_ = false;
	};

	// RAII 段：window 为空（诊断关闭）时不读时钟、不做任何事；End 可提前结束。
	class Scope
	{
	public:
		using Clock = double (*)();
		Scope(Window* window, Section section, Clock clock) noexcept
			: window_(window), clock_(clock)
		{
			if (!window_) return;
			startMs_ = clock_();
			previous_ = window_->Enter(section, startMs_);
		}
		~Scope() { End(); }
		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;
		void End() noexcept
		{
			if (!window_) return;
			window_->Leave(previous_, startMs_, clock_());
			window_ = nullptr;
		}

	private:
		Window* window_ = nullptr;
		Clock clock_ = nullptr;
		double startMs_ = 0.0;
		Section previous_ = Section::Other;
	};
}
