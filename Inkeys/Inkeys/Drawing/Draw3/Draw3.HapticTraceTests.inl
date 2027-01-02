// 触觉轨迹自检（E0 生产基线）。由 Draw3.HiddenWindowTest.cpp 在其命名空间末尾包含，复用 Check/Report。
// 契约见 .trellis/tasks/12-10-haptic-e-arbiter-refactor/research/e0-scenario-reachability.md（§2、§9）。
// 只用隐藏窗口；绘制线程由步进锁逐轮放行，注入只在其停于循环顶部时进行。

namespace
{
	namespace HapticTrace
	{
		using namespace std::chrono_literals;
		using Haptics::TracePoint;

		const char* WaveformName(HapticContinuousFeedback feedback) noexcept
		{
			switch (feedback)
			{
			case HapticContinuousFeedback::InkContinuous: return "Ink";
			case HapticContinuousFeedback::PencilContinuous: return "Pencil";
			case HapticContinuousFeedback::MarkerContinuous: return "Marker";
			case HapticContinuousFeedback::ChiselMarkerContinuous: return "Chisel";
			case HapticContinuousFeedback::BrushContinuous: return "Brush";
			case HapticContinuousFeedback::EraserContinuous: return "Eraser";
			case HapticContinuousFeedback::GalaxyPenContinuous: return "Galaxy";
			}
			return "?";
		}

		const char* PhaseName(std::uint32_t phase) noexcept
		{
			switch (static_cast<ContactPhase>(phase))
			{
			case ContactPhase::Down: return "Down";
			case ContactPhase::Move: return "Move";
			case ContactPhase::Up: return "Up";
			case ContactPhase::Cancelled: return "Cancelled";
			}
			return "?";
		}

		struct RecordedEvent
		{
			std::uint64_t seq = 0;
			Haptics::TraceEvent event;
			std::string text; // event.text 的拷贝（原指针可能指向临时字符串字面量以外的存储）
		};

		enum class ThreadState { Starting, Running, Parked, Waiting, Exited };

		// 录制后端 + 轨迹接缝 + 步进锁。后端命令与标记都在绘制线程到达；测试线程只读快照。
		class Recorder final : public IHapticBackend, public Haptics::ITraceSink
		{
		public:
			// —— 后端：记录每次调用与返回值；返回值模型按 PenHapticFeedbackImpl 的分支语义（可达性表 §2.4、§4.3）。
			bool Initialize() noexcept override { std::scoped_lock lock(mutex_); CommandLocked("Initialize", "", 1); return true; }
			void Shutdown() noexcept override { std::scoped_lock lock(mutex_); CommandLocked("Shutdown", "", -1); }
			void SetEnabled(bool enabled) noexcept override
			{
				std::scoped_lock lock(mutex_);
				enabled_ = enabled;
				if (!enabled) attached_ = 0;
				CommandLocked("SetEnabled", enabled ? "1" : "0", -1);
			}
			void LogDiagnosticsSnapshot() noexcept override { std::scoped_lock lock(mutex_); ++b6InStep_; }
			bool AttachPointerId(std::uint32_t pointerId) noexcept override
			{
				std::scoped_lock lock(mutex_);
				bool ok = enabled_ && pointerId != 0;
				if (ok && failAttach_ == pointerId) { failAttach_ = 0; ok = false; }
				if (ok) attached_ = pointerId;
				CommandLocked("Attach", PointerLabel(pointerId), ok ? 1 : 0);
				return ok;
			}
			void DetachPointer() noexcept override { std::scoped_lock lock(mutex_); attached_ = 0; CommandLocked("Detach", "", -1); }
			bool PlayDiscrete(HapticDiscreteFeedback feedback, double intensity) noexcept override
			{
				std::scoped_lock lock(mutex_);
				bool ok = enabled_ && attached_ != 0;
				if (ok && failSend_) { failSend_ = false; ok = false; }
				char args[48]{};
				std::snprintf(args, sizeof(args), "%s %.2f", feedback == HapticDiscreteFeedback::Click ? "Click" : "Other", intensity);
				CommandLocked("Play", args, ok ? 1 : 0);
				return ok;
			}
			bool TickContinuous(HapticContinuousFeedback feedback, double intensity) noexcept override
			{
				std::scoped_lock lock(mutex_);
				bool ok = enabled_ && attached_ != 0;
				if (ok && failSend_) { failSend_ = false; ok = false; }
				std::string args = WaveformName(feedback);
				if (intensity >= 0.0) { char extra[24]{}; std::snprintf(extra, sizeof(extra), " %.2f", intensity); args += extra; }
				CommandLocked("Tick", args, ok ? 1 : 0);
				return ok;
			}
			void StopFeedback() noexcept override { std::scoped_lock lock(mutex_); CommandLocked("Stop", "", -1); }

			// —— 接缝 ——
			void Mark(const Haptics::TraceEvent& event) noexcept override
			{
				std::unique_lock lock(mutex_);
				RecordedEvent recorded{ ++seq_, event, event.text ? event.text : "" };
				if (event.point != TracePoint::Site) pendingSite_ = 0;
				switch (event.point)
				{
				case TracePoint::Site: pendingSite_ = event.a; break;
				case TracePoint::Section:
					FlushGateLocked();
					++sectionsInStep_;
					++sectionStarts_;
					break;
				case TracePoint::SectionEnd:
					FlushGateLocked();
					++sectionEnds_;
					break;
				case TracePoint::IdleWait:
					if (event.a == 0 || event.a == 2 || event.a == 4 || event.a == 5) { state_ = ThreadState::Waiting; waitSeq_ = seq_; waitKind_ = event.a; waitStart_ = std::chrono::steady_clock::now(); }
					break;
				case TracePoint::PointerTakeLeave:
					if (event.a) LineLocked("mb TakeLeave");
					else ++leave0InStep_;
					break;
				case TracePoint::PointerTake:
				{
					char text[96]{};
					std::snprintf(text, sizeof(text), "mb Take %s cursor=%u rev=%llu hint=%lld", PointerLabel(event.a).c_str(), event.b,
						static_cast<unsigned long long>(event.c), static_cast<long long>(event.value));
					LineLocked(text);
					break;
				}
				case TracePoint::PointerReset:
					if (recorded.text != "gate" || event.value) LineLocked("mb Reset @" + recorded.text);
					break;
				case TracePoint::PointerBegin:
				{
					char text[96]{};
					std::snprintf(text, sizeof(text), "mb Begin cursor=%u cid=%llu -> %u %s", event.a,
						static_cast<unsigned long long>(event.c), event.b, recorded.text.empty() ? "none" : recorded.text.c_str());
					LineLocked(text);
					break;
				}
				case TracePoint::PointerEnd:
					ResolveEndLocked(2);
					if (event.value >= 0)
					{
						char text[64]{};
						std::snprintf(text, sizeof(text), "mb End cid=%u cancelled=%u%s%s", event.a, event.b,
							recorded.text.empty() ? "" : " ", recorded.text.c_str());
						pendingEnd_ = text; // 结果在随后的 PointerEndResult（或掌触处紧随的 Stop）结算
					}
					break;
				case TracePoint::PointerEndResult:
					ResolveEndLocked(event.b);
					break;
				case TracePoint::ClickPass:
					undisposed_.erase(event.object);
					break;
				case TracePoint::ClickTake:
					FlushGateLocked();
					if (!event.a && !event.object) ++click0InStep_;
					if (event.a)
					{
						char text[96]{};
						std::snprintf(text, sizeof(text), "click drop %u last=%s reason=%s", event.a,
							PointerLabel(event.b).c_str(), recorded.text.c_str());
						LineLocked(text);
					}
					if (event.object)
					{
						const auto label = ClickLabelLocked(event.object);
						LineLocked("click take " + label);
						undisposed_[event.object] = true;
					}
					break;
				case TracePoint::ClickGate:
					undisposed_.erase(event.object);
					LineLocked("click gate " + ClickLabelLocked(event.object));
					break;
				case TracePoint::ClickHold:
					undisposed_.erase(event.object);
					LineLocked("click hold " + ClickLabelLocked(event.object));
					break;
				case TracePoint::ClickExpire:
					undisposed_.erase(event.object);
					LineLocked("click expire " + ClickLabelLocked(event.object) + " reason=" + recorded.text);
					break;
				case TracePoint::HoverLayer:
				{
					char text[96]{};
					std::snprintf(text, sizeof(text), "hover %s cursor=%u reason=%s", event.a == 1 ? "control" : event.a == 2 ? "withhold" : "canvas",
						event.b, recorded.text.c_str());
					LineLocked(text);
					break;
				}
				case TracePoint::Route:
					// 控制唤醒出队 / ACK 只作回执与屏障点，不进文本（次数随窗口事件变化）。
					if (recorded.text != "down" && recorded.text != "control" && recorded.text != "control-acked")
					{
						char text[96]{};
						std::snprintf(text, sizeof(text), "route %s cid=%u", recorded.text.c_str(), event.a);
						LineLocked(text);
					}
					break;
				case TracePoint::Consume:
					if (!event.value && (event.b == static_cast<std::uint32_t>(ContactPhase::Up) ||
						event.b == static_cast<std::uint32_t>(ContactPhase::Cancelled)))
					{
						char text[64]{};
						std::snprintf(text, sizeof(text), "consume cid=%u %s", event.a, PhaseName(event.b));
						LineLocked(text);
					}
					break;
				case TracePoint::Retire:
				{
					char text[48]{};
					std::snprintf(text, sizeof(text), "retire cid=%u", event.a);
					LineLocked(text);
					break;
				}
				case TracePoint::Seal:
					LineLocked(event.a ? "seal force=1" : "seal force=0");
					break;
				case TracePoint::Skip:
					if (recorded.text != "recovery" || event.value) LineLocked("skip " + recorded.text);
					break;
				default: break;
				}
				// 掌触处（M18 单语句 if）结果为真时无标记，只能由紧随的 B20 Stop 确认；其他事件先到即为未配对。
				if (!pendingEnd_.empty() && event.point != TracePoint::PointerEnd && event.point != TracePoint::PointerEndResult &&
					event.point != TracePoint::Site) ResolveEndLocked(2);
				if (event.point != TracePoint::IdleWait && state_ == ThreadState::Waiting) state_ = ThreadState::Running;
				events_.push_back(std::move(recorded));
				changed_.notify_all();
				// 分支屏障（§4.2）：仅测试布置的停点；等待时释放本锁。
				if (barrierArmed_ && event.point == barrierPoint_ && event.a == barrierA_)
				{
					barrierHit_ = true;
					changed_.notify_all();
					changed_.wait(lock, [&] { return !barrierArmed_; });
					barrierHit_ = false;
				}
			}

			void ArmBarrier(TracePoint point, std::uint32_t a) { std::scoped_lock lock(mutex_); barrierPoint_ = point; barrierA_ = a; barrierArmed_ = true; barrierHit_ = false; }
			bool WaitBarrierHit() { return WaitFor([&] { return barrierHit_; }); }
			void ReleaseBarrier() { std::scoped_lock lock(mutex_); barrierArmed_ = false; changed_.notify_all(); }
			// 放行一轮但不等待其停下（用于分支屏障）。
			void GrantNoWait() { std::scoped_lock lock(mutex_); if (state_ == ThreadState::Parked) { ++grants_; changed_.notify_all(); } }
			// 逐轮放行直到撞到已布置的分支屏障（Settle 后的首轮不一定走空闲分支）。
			bool GrantUntilBarrier(unsigned maxIterations)
			{
				for (unsigned i = 0; i < maxIterations; ++i)
				{
					// 先等回到停点（中性唤醒之后线程要处理完控制唤醒才停住）。
					if (!WaitFor([&] { return barrierHit_ || state_ == ThreadState::Parked || state_ == ThreadState::Exited; }))
						return false;
					std::uint64_t parks = 0;
					{
						std::scoped_lock lock(mutex_);
						if (barrierHit_) return true;
						if (state_ != ThreadState::Parked) return false;
						parks = parks_;
						++grants_;
						changed_.notify_all();
					}
					if (!WaitFor([&] { return barrierHit_ || parks_ > parks || state_ == ThreadState::Waiting || state_ == ThreadState::Exited; }))
						return false;
					std::scoped_lock lock(mutex_);
					if (barrierHit_) return true;
					if (state_ == ThreadState::Exited) return false;
					// 等待标记在真实等待之前发布，可能立即返回；中性唤醒带回停点后继续逐轮放行。
					if (state_ == ThreadState::Waiting && wake_) wake_();
				}
				return false;
			}
			// 逐轮放行直到紧邻无限 WaitDequeue 的标记（a=5）；此后发布的输入必在该次等待返回后立即处理。期间不得产生轨迹行。
			bool GrantUntilWaiting(unsigned maxIterations)
			{
				const auto before = LineCount();
				for (unsigned i = 0; i < maxIterations; ++i)
				{
					if (!WaitFor([&] { return state_ == ThreadState::Parked || (state_ == ThreadState::Waiting && waitKind_ == 5) ||
						state_ == ThreadState::Exited; })) return false;
					{
						std::scoped_lock lock(mutex_);
						if (state_ == ThreadState::Waiting && waitKind_ == 5) return lines_.size() == before;
						if (state_ != ThreadState::Parked) return false;
					}
					if (!GrantOne()) return false;
					std::scoped_lock lock(mutex_);
					if (state_ == ThreadState::Waiting && waitKind_ == 5) return lines_.size() == before;
					// 其他等待（定时 / 立即返回）：用中性唤醒带回停点后继续。
					if (state_ == ThreadState::Waiting && wake_) wake_();
				}
				return false;
			}
			bool StillWaitingFor(std::chrono::milliseconds duration)
			{
				std::uint64_t ends = 0;
				{ std::scoped_lock lock(mutex_); if (state_ != ThreadState::Waiting) return false; ends = sectionEnds_; }
				(void)WaitFor([&] { return state_ != ThreadState::Waiting; }, duration);
				std::scoped_lock lock(mutex_);
				return state_ == ThreadState::Waiting && sectionEnds_ == ends;
			}

			void Park() noexcept override
			{
				std::unique_lock lock(mutex_);
				pendingSite_ = 0;
				FlushGateLocked();
				state_ = ThreadState::Parked;
				++parks_;
				changed_.notify_all();
				changed_.wait(lock, [&] { return freeRun_ || grants_ > 0; });
				if (!freeRun_) --grants_;
				state_ = ThreadState::Running;
				changed_.notify_all();
			}

			std::uint64_t Now() noexcept override
			{
				return manualClock_.load(std::memory_order_acquire) ? clock_.load(std::memory_order_acquire) : GetTickCount64();
			}

			bool Inject(Haptics::TraceInject point) noexcept override
			{
				std::scoped_lock lock(mutex_);
				const auto bit = 1u << static_cast<unsigned>(point);
				if ((inject_ & bit) == 0) return false;
				inject_ &= ~bit;
				return true;
			}

			// 悬停层接缝（E2b）：只在场景启用后替换上层提交键与层命中，并逐次记录命中（每段至多一次、静止样本 0 次）。
			bool HoverLayersForTest(std::uint64_t& key) noexcept override
			{
				std::scoped_lock lock(mutex_);
				if (!hoverSeam_) return false;
				key = hoverLayersKey_;
				return true;
			}
			bool HoverHitForTest(float x, float y, bool& control) noexcept override
			{
				std::scoped_lock lock(mutex_);
				if (!hoverSeam_) return false;
				control = !hoverForceCanvas_ && std::any_of(hoverControls_.begin(), hoverControls_.end(), [&](const RECT& rect)
					{ return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom; });
				char text[64]{};
				std::snprintf(text, sizeof(text), "hover hit %.0f,%.0f -> %s", x, y, control ? "control" : "canvas");
				LineLocked(text);
				return true;
			}

			bool RouteClaimedForTest() noexcept override
			{
				std::scoped_lock lock(mutex_);
				return std::exchange(routeClaimed_, false);
			}

			// —— 测试线程 ——
			void ArmRouteClaimed() { std::scoped_lock lock(mutex_); routeClaimed_ = true; }
			void EnableHoverSeam(bool forceCanvas) { std::scoped_lock lock(mutex_); hoverSeam_ = true; hoverForceCanvas_ = forceCanvas; }
			void SetHoverControls(std::vector<RECT> controls) { std::scoped_lock lock(mutex_); hoverControls_ = std::move(controls); ++hoverLayersKey_; }
			void ArmInject(Haptics::TraceInject point) { std::scoped_lock lock(mutex_); inject_ |= 1u << static_cast<unsigned>(point); }
			void FailNextAttach(std::uint32_t pointerId) { std::scoped_lock lock(mutex_); failAttach_ = pointerId; }
			void FailNextSend() { std::scoped_lock lock(mutex_); failSend_ = true; }
			void SetManualClock(std::uint64_t value) { clock_.store(value, std::memory_order_release); manualClock_.store(true, std::memory_order_release); }
			void SetRealClock() { manualClock_.store(false, std::memory_order_release); }
			void AdvanceClock(std::uint64_t ms) { clock_.fetch_add(ms, std::memory_order_acq_rel); }
			void LabelClick(const void* source, std::string label) { std::scoped_lock lock(mutex_); clickLabels_[source] = std::move(label); }
			// countSections=false：自由运行的步骤（setup / exit）轮数不定，不输出段数。
			void BeginStep(const std::string& name, bool countSections = true)
			{
				std::scoped_lock lock(mutex_);
				FlushGateLocked();
				if (stepLines_ && !step_.empty()) FinishStepLocked();
				step_ = name;
				sectionsInStep_ = b6InStep_ = leave0InStep_ = click0InStep_ = 0;
				stepLines_ = countSections;
				lines_.push_back("#" + name);
			}
			void EndScenario()
			{
				std::scoped_lock lock(mutex_);
				FlushGateLocked();
				if (stepLines_ && !step_.empty()) FinishStepLocked();
				step_.clear();
				// 取出后既未播放、也未被门禁 / 异笔保留或失效丢弃的 Click：仲裁器遗漏处置，判失败。
				for (const auto& [source, pending] : undisposed_) { ++anomalies_; lines_.push_back("click undisposed " + ClickLabelLocked(source)); }
				undisposed_.clear();
			}
			std::vector<std::string> Lines() const { std::scoped_lock lock(mutex_); return lines_; }
			std::uint64_t Seq() const { std::scoped_lock lock(mutex_); return seq_; }
			std::size_t LineCount() const { std::scoped_lock lock(mutex_); return lines_.size(); }
			void SetFreeRun(bool freeRun) { std::scoped_lock lock(mutex_); freeRun_ = freeRun; changed_.notify_all(); }
			void MarkExited() { std::scoped_lock lock(mutex_); state_ = ThreadState::Exited; changed_.notify_all(); }
			void NoteControlApplied() { Mark({ .point = TracePoint::IdleWait, .a = 9 }); }

			// 在锁内检查谓词；期间泵本线程消息（夹具窗口属于测试线程）。
			template <typename Predicate>
			bool WaitFor(Predicate&& predicate, std::chrono::milliseconds timeout = 5000ms)
			{
				const auto deadline = std::chrono::steady_clock::now() + timeout;
				for (;;)
				{
					{
						std::unique_lock lock(mutex_);
						if (predicate()) return true;
						if (std::chrono::steady_clock::now() >= deadline) return false;
						changed_.wait_for(lock, 2ms);
					}
					MSG message;
					while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
					{
						TranslateMessage(&message);
						DispatchMessageW(&message);
					}
				}
			}

			// 放行一轮，等其回到停点、进入真实等待或退出。
			bool GrantOne(std::chrono::milliseconds timeout = 5000ms)
			{
				std::uint64_t parks = 0, seq = 0;
				{
					std::scoped_lock lock(mutex_);
					if (state_ != ThreadState::Parked) return state_ == ThreadState::Waiting;
					parks = parks_;
					seq = seq_;
					++grants_;
					changed_.notify_all();
				}
				return WaitFor([&] { return parks_ > parks || (state_ == ThreadState::Waiting && waitSeq_ > seq) ||
					state_ == ThreadState::Exited; }, timeout);
			}

			// 逐轮放行直到回执出现且其后完成 k 个触觉段（回执所在段计 1）。
			template <typename Receipt>
			bool RunUntil(std::uint64_t fromSeq, Receipt&& receipt, unsigned k, std::string& error)
			{
				for (unsigned guard = 0; guard < 400; ++guard)
				{
					if (!WaitStopped(5000ms)) { error = "draw thread did not reach a stop point"; return false; }
					std::uint64_t receiptSeq = 0;
					unsigned endsAfter = 0;
					ThreadState state;
					{
						std::scoped_lock lock(mutex_);
						for (const auto& event : events_)
						{
							if (event.seq <= fromSeq) continue;
							if (!receiptSeq && receipt(event)) receiptSeq = event.seq;
							else if (receiptSeq && event.event.point == TracePoint::SectionEnd) ++endsAfter;
						}
						state = state_;
					}
					if (receiptSeq && endsAfter >= k) return Settle(error);
					if (state == ThreadState::Exited) { error = "draw thread exited before receipt"; return false; }
					if (state == ThreadState::Waiting)
					{
						// 等待可能因已有唤醒立即返回；短暂观察后仍在等待才判失败。
						if (WaitFor([&] { return state_ != ThreadState::Waiting; }, 500ms)) continue;
						error = receiptSeq ? "draw thread idle before k sections" : "draw thread idle before receipt";
						return false;
					}
					if (!GrantOne()) { error = "draw thread did not return to a stop point"; return false; }
				}
				error = "receipt not reached within 400 iterations";
				return false;
			}

			// 步骤结束：必须以停点确认（Running 时继续等）。等待标记在真实等待之前发布（可能立即返回）：
			// 先观察 30 ms 线程是否自行离开；仍在等待才发中性控制唤醒，并以停点计数确认回到新的循环顶部。
			// 中性区间不得产生轨迹行（§9.8）。
			bool Settle(std::string& error)
			{
				for (unsigned attempt = 0; attempt < 50; ++attempt)
				{
					if (!WaitStopped(5000ms)) { error = "draw thread did not stop after the step"; return false; }
					std::uint64_t parks = 0;
					std::size_t before = 0;
					{
						std::scoped_lock lock(mutex_);
						if (state_ == ThreadState::Parked || state_ == ThreadState::Exited) return true;
						if (state_ != ThreadState::Waiting) continue;
						parks = parks_;
						before = lines_.size();
					}
					if (WaitFor([&] { return state_ != ThreadState::Waiting; }, 30ms)) continue;
					if (wake_) wake_();
					if (!WaitFor([&] { return parks_ > parks || state_ == ThreadState::Exited; }))
					{
						error = "neutral wake did not return to the loop top";
						return false;
					}
					std::scoped_lock lock(mutex_);
					if (lines_.size() != before)
					{
						error = "neutral wake produced haptic events: " + lines_.back();
						return false;
					}
					return true;
				}
				error = "draw thread never settled at the loop top";
				return false;
			}

			void SetNeutralWake(std::function<void()> wake) { wake_ = std::move(wake); }
			bool WaitStopped(std::chrono::milliseconds timeout)
			{
				return WaitFor([&] { return state_ != ThreadState::Running && state_ != ThreadState::Starting; }, timeout);
			}
			// 不发任何唤醒，等绘制线程自行离开等待并回到停点（W6e：期限等待自行返回）。
			std::chrono::steady_clock::time_point WaitStartedAt() { std::scoped_lock lock(mutex_); return waitStart_; }
			bool WaitParked(std::chrono::milliseconds timeout)
			{
				return WaitFor([&] { return state_ == ThreadState::Parked; }, timeout);
			}
			bool WaitExited(std::chrono::milliseconds timeout) { return WaitFor([&] { return state_ == ThreadState::Exited; }, timeout); }
			std::string DumpRecent(std::size_t count) const
			{
				std::scoped_lock lock(mutex_);
				std::string out;
				const auto begin = lines_.size() > count ? lines_.size() - count : 0;
				for (auto i = begin; i < lines_.size(); ++i) out += "  " + lines_[i] + "\n";
				return out;
			}
			ThreadState State() const { std::scoped_lock lock(mutex_); return state_; }
			unsigned Anomalies() const { std::scoped_lock lock(mutex_); return anomalies_; }

			mutable std::mutex mutex_;
			std::condition_variable changed_;
			std::vector<RecordedEvent> events_;

		private:
			std::string PointerLabel(std::uint32_t pointerId) const
			{
				char text[24]{};
				if (pointerId >= kTestPointerIdBase) std::snprintf(text, sizeof(text), "p%u", pointerId - kTestPointerIdBase);
				else std::snprintf(text, sizeof(text), "#%u", pointerId);
				return text;
			}
			std::string ClickLabelLocked(const void* source) const
			{
				const auto found = clickLabels_.find(source);
				return found != clickLabels_.end() ? found->second : "ui";
			}
			void LineLocked(const std::string& text)
			{
				char prefix[16]{};
				if (stepLines_) std::snprintf(prefix, sizeof(prefix), "s%u ", sectionsInStep_);
				else std::snprintf(prefix, sizeof(prefix), "s- ");
				lines_.push_back(prefix + text);
			}
			void CommandLocked(const char* name, const std::string& args, int result)
			{
				if (!pendingEnd_.empty())
					ResolveEndLocked(pendingSite_ == 20 && std::string_view(name) == "Stop" ? 1 : 2);
				std::string text;
				// B13 位置上的 Detach 只能来自身份不符分支（B14，含 M14 Reset）。
				const auto site = pendingSite_ == 13 && std::string_view(name) == "Detach" ? 14u : pendingSite_;
				if (site) { char label[8]{}; std::snprintf(label, sizeof(label), "B%u ", site); text = label; }
				else text = "B? ";
				text += name;
				if (!args.empty()) text += " " + args;
				if (result >= 0) text += result ? " -> 1" : " -> 0";
				pendingSite_ = 0;
				LineLocked(text);
				++seq_;
				events_.push_back({ seq_, { .point = TracePoint::Site, .a = 0, .value = 1 }, text });
				changed_.notify_all();
			}
			void FlushGateLocked()
			{
				if (pendingGate_.empty()) return;
				LineLocked("click gate " + pendingGate_);
				pendingGate_.clear();
			}
			void FinishStepLocked()
			{
				ResolveEndLocked(2);
				// 段数与空取 / B6 次数一并冻结：空 TakeLeave、空 Click Take 与 B6 每段各一次（§2.4）。
				char text[96]{};
				std::snprintf(text, sizeof(text), "  sections=%u b6=%u leave0=%u click0=%u", sectionsInStep_, b6InStep_, leave0InStep_, click0InStep_);
				lines_.push_back(text);
			}
			void ResolveEndLocked(std::uint32_t result)
			{
				if (pendingEnd_.empty()) return;
				auto text = std::move(pendingEnd_);
				pendingEnd_.clear();
				if (result > 1) ++anomalies_; // 未配对的 End 结果：判失败
				LineLocked(text + (result == 1 ? " -> 1" : result == 0 ? " -> 0" : " -> ?"));
			}

			bool enabled_ = true;
			std::uint32_t attached_ = 0, failAttach_ = 0, pendingSite_ = 0;
			bool failSend_ = false;
			unsigned inject_ = 0;
			std::uint64_t seq_ = 0, parks_ = 0, waitSeq_ = 0, sectionStarts_ = 0, sectionEnds_ = 0;
			unsigned grants_ = 0, sectionsInStep_ = 0, b6InStep_ = 0, leave0InStep_ = 0, click0InStep_ = 0;
			std::string pendingEnd_;
			std::uint32_t waitKind_ = 0;
			unsigned anomalies_ = 0;
			bool freeRun_ = true, stepLines_ = false;
			ThreadState state_ = ThreadState::Starting;
			std::string step_, pendingGate_;
			std::vector<std::string> lines_;
			std::map<const void*, std::string> clickLabels_;
			std::map<const void*, bool> undisposed_;
			std::atomic_bool manualClock_ = false;
			std::atomic<std::uint64_t> clock_ = 1000000;
			std::function<void()> wake_;
			bool barrierArmed_ = false, barrierHit_ = false;
			TracePoint barrierPoint_ = TracePoint::Iter;
			std::uint32_t barrierA_ = 0;
			bool hoverSeam_ = false, hoverForceCanvas_ = false, routeClaimed_ = false;
			std::chrono::steady_clock::time_point waitStart_{};
			std::vector<RECT> hoverControls_;
			std::uint64_t hoverLayersKey_ = 1;
		};

		// —— 伪造 Pointer 查询（进程级，仅保留区间 ID）——
		struct PointerTable
		{
			std::mutex mutex;
			std::map<std::uint32_t, PointerDetailsForTest> entries;
		};
		// 首次使用时构造：正式程序启动时本文件不产生任何动态初始化。
		PointerTable& Pointers() { static PointerTable table; return table; }

		bool ProvidePointer(void* context, std::uint32_t pointerId, PointerDetailsForTest& details) noexcept
		{
			auto* table = static_cast<PointerTable*>(context);
			std::scoped_lock lock(table->mutex);
			const auto found = table->entries.find(pointerId);
			if (found == table->entries.end()) return false;
			details = found->second;
			return true;
		}

		struct Fixture;
		Fixture* activeFixture = nullptr; // 夹具窗口过程只在测试线程运行

		LRESULT CALLBACK FixtureWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

		constexpr POINT kWindowOrigin{ -30000, -30000 };
		constexpr int kWidth = 320, kHeight = 240;

		struct ScenarioOptions
		{
			bool hapticFeedbackEnabled = true;
			bool manualClock = true;
			bool ulw = true;
			DrawingTool tool = DrawingTool::Pen;
			bool deviceProbe = false; // X5：装 hiddenTestControls 探针以使用已有 loseDevice 钩子
			bool whiteboard = false;  // Tier A-W：隐藏 Opaque DComp 白板目标（S33 / X3）
		};

		struct Fixture
		{
			Recorder recorder;
			ContactInputCoordinator input;
			WindowController window;
			Haptics::ClickMailbox clicks;
			HWND primary = nullptr, auxiliary = nullptr;
			std::thread drawThread;
			std::atomic_bool ready = false, initFailed = false;
			std::mutex bridgeMutex;
			std::vector<std::function<void(DrawingController&)>> bridgeOps;
			DrawingController* controller = nullptr;
			std::string error;
			std::uint64_t stepStartSeq = 0;
			std::size_t stepLineStart = 0;
			unsigned stepIndex = 0;
			std::vector<Haptics::Click> keepAlive;
			ScenarioOptions options;
			std::atomic_bool environmentPending = false;
			bool expectRunException = false;
			WhiteboardControlsTestProbe deviceProbe;
			std::atomic_bool injectWhiteboardFailure = false, recreationRequested = false;     // X9：预期 Run 因注入的调试故障抛出
			std::atomic_bool runThrew = false;
			std::string runError;                // 绘制线程写、join 后测试线程读
			std::size_t noB21From = SIZE_MAX;    // X9：自故障步起不得出现 B21
			unsigned pumpRemaining = 0;          // 仅在停点设置，泵回调在绘制线程读写
			std::function<void()> pumpAction;    // 首次泵回调内执行（泵内注入例外，§9.8）

			bool Start(const ScenarioOptions& scenarioOptions)
			{
				options = scenarioOptions;
				const HINSTANCE instance = GetModuleHandleW(nullptr);
				static const ATOM atom = [&]
				{
					WNDCLASSEXW wc{ sizeof(wc) };
					wc.lpfnWndProc = FixtureWindowProc;
					wc.hInstance = instance;
					wc.lpszClassName = L"Inkeys.Draw3.HapticTrace.Fixture";
					return RegisterClassExW(&wc);
				}();
				if (!atom) { error = "register window class"; return false; }
				activeFixture = this;
				primary = CreateWindowExW((options.whiteboard ? WS_EX_NOREDIRECTIONBITMAP : WS_EX_LAYERED) | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
					L"Inkeys.Draw3.HapticTrace.Fixture", L"Inkeys haptic trace", WS_POPUP, kWindowOrigin.x, kWindowOrigin.y, kWidth, kHeight,
					nullptr, nullptr, instance, nullptr);
				if (!options.whiteboard)
					auxiliary = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Inkeys.Draw3.HapticTrace.Fixture",
						L"Inkeys haptic trace aux", WS_POPUP, kWindowOrigin.x, kWindowOrigin.y, kWidth, kHeight, nullptr, nullptr, instance, nullptr);
				if (!primary || (!options.whiteboard && !auxiliary)) { error = "create hidden fixture windows"; return false; }
				if (!window.AttachExternal(primary)) { error = "attach fixture window"; return false; }
				window.SetInputCoordinator(&input);
				window.SetGpuTransparentComposition(false);
				window.SetSelectionMode(false);
				window.SetActiveTool(options.tool);
				window.SetAutoSaveEnabled(false);
				window.SetCrashRecoverInkEnabled(false);
				clicks.Start();
				// 隐藏窗口经原 WndProc 置触觉可见位（§1.1）；在绘制线程启动前完成，首轮门禁即为开放。
				SendMessageW(primary, WM_SHOWWINDOW, TRUE, 0);
				if (options.manualClock) recorder.SetManualClock(1000000);
				else recorder.SetRealClock();
				recorder.SetNeutralWake([this] { (void)input.PublishControlWake(); });
				recorder.BeginStep("setup", false);
				const Targets::EnvironmentTarget target = options.whiteboard
					? Targets::EnvironmentTarget{ Bridge::Workspace::Whiteboard, primary, nullptr, TargetPresentationKind::OpaqueWindow, 1 }
					: Targets::EnvironmentTarget{ Bridge::Workspace::Desktop, primary, auxiliary, TargetPresentationKind::TransparentOverlay, 1 };
				drawThread = std::thread([this, target]
				{
					GraphicsDeviceResources graphics;
					InkRenderer renderer;
					auto sessions = std::make_shared<TargetPresentationSessions>();
					TransparentPresentationOptions presentationOptions;
					if (!options.whiteboard)
					{
						presentationOptions.requiredMode = TransparentPresentMode::UlwDirtyRect;
						presentationOptions.requireMode = true;
					}
					presentationOptions.enableWaitableWait = false;
					TransparentPresentationCallbacks callbacks;
					callbacks.setExtendedStyleFlags = [](void*, HWND hwnd, DWORD set, DWORD clear)
					{
						SetLastError(ERROR_SUCCESS);
						const auto previous = SetWindowLongPtrW(hwnd, GWL_EXSTYLE, (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | set) & ~LONG_PTR(clear));
						return previous != 0 || GetLastError() == ERROR_SUCCESS;
					};
					if (!InitializeGraphicsDevice(graphics) ||
						!sessions->Create(target, graphics, renderer, kWidth, kHeight, callbacks, presentationOptions))
					{
						initFailed = true;
						recorder.MarkExited();
						return;
					}
					DrawingControllerRuntimeObserver observer;
					observer.context = this;
					observer.controlWake = [](void* context, ControlWakeKind)
					{
						auto* fixture = static_cast<Fixture*>(context);
						std::vector<std::function<void(DrawingController&)>> ops;
						{
							std::scoped_lock lock(fixture->bridgeMutex);
							ops.swap(fixture->bridgeOps);
						}
						for (auto& op : ops) op(*fixture->controller);
						if (!ops.empty()) fixture->recorder.NoteControlApplied();
					};
					observer.hapticTrace = &recorder;
					if (options.deviceProbe) observer.hiddenTestControls = &deviceProbe;
					if (options.whiteboard)
					{
						// 白板重建（DC:33255 起）：注入已有的白板合成失败钩子，重建请求只登记、不替换目标（随后以挂起分支跳过，退出结束）。
						observer.injectWhiteboardFailure = &injectWhiteboardFailure;
						observer.requestWhiteboardRecreation = [](void* context, const EnvironmentTarget&)
						{ static_cast<Fixture*>(context)->recreationRequested.store(true, std::memory_order_release); };
					}
					// J4：测试实现的环境泵（只覆盖 DC 泵分支的跳过 / 返回 false 两态，§1.1）；回调在绘制线程执行。
					observer.environmentPending = &environmentPending;
					observer.environmentPump = [](void* context, const EnvironmentDrawState&, const std::function<void()>&,
						const std::function<bool()>&, const std::function<void(std::uint64_t, Bridge::Workspace)>&, double& wait) -> bool
					{
						auto* fixture = static_cast<Fixture*>(context);
						wait = 1.0;
						if (auto action = std::exchange(fixture->pumpAction, nullptr)) action();
						if (fixture->pumpRemaining) { --fixture->pumpRemaining; return true; }
						fixture->environmentPending.store(false, std::memory_order_release);
						return false;
					};
					auto configuration = CreateStrokeModelConfiguration(96);
					configuration.hapticFeedbackEnabled = options.hapticFeedbackEnabled;
					DrawingController drawing(input, window, renderer, sessions, configuration, observer, nullptr, &recorder, &clicks);
					controller = &drawing;
					CursorSettings settings;
					settings.tablet = settings.touch = CursorStyle::Dot;
					drawing.SetCursorSettings(settings);
					drawing.SetGeneralDrawingOptions(true, InkPredictionMode::Disabled);
					drawing.SetMultiTouchToolOptions(kMultiTouchToolPen);
					drawing.SetInterruptedStrokeReconnectEnabled(false);
					drawing.ClearCanvas();
					window.RequestFullPresent();
					ready = true;
					try { drawing.Run(); }
					catch (const std::exception& exception) { runError = exception.what(); runThrew = true; }
					catch (...) { runError = "non-std exception"; runThrew = true; }
					controller = nullptr;
					recorder.MarkExited();
				});
				// 启动含线程与图形设备的创建，不是被测内容；处理器占满时可能很慢，与下方退出同样放宽。
				if (!recorder.WaitFor([&] { return ready.load() || initFailed.load(); }, 40000ms) || initFailed)
				{
					error = "draw thread initialization";
					return false;
				}
				// 首帧自由运行至静止，再切步进锁。
				recorder.SetFreeRun(false);
				if (!recorder.WaitStopped(10000ms))
				{
					error = "draw thread never reached a stop point";
					return false;
				}
				if (!recorder.Settle(error)) return false;
				// setup 只允许构造期 B1：门禁在首轮前已开放（可见位先置），任何邮箱 / 门禁事件都是夹具缺陷。
				const auto lines = recorder.Lines();
				const std::string expected = std::string("s- B1 SetEnabled ") + (options.hapticFeedbackEnabled ? "1" : "0");
				if (lines.size() != 2 || lines[1] != expected)
				{
					error = "unexpected setup events (" + std::to_string(lines.size()) + " lines)";
					return false;
				}
				return true;
			}

			// 退出：先撤所有屏障；正常路径在步进锁下请求退出并只放行一轮，断言 B21（预期异常的场景断言无 B21）。
			void Stop()
			{
				recorder.ReleaseBarrier();
				if (drawThread.joinable())
				{
					const bool orderly = error.empty() && !expectRunException && recorder.State() == ThreadState::Parked;
					recorder.BeginStep("exit", orderly);
					const auto exitStart = recorder.LineCount();
					window.RequestExit();
					// 退出要汇合识别线程，而线程结束需要系统的加载器锁。处理器占满时，显卡驱动的后台线程可能占着它几秒
					// 到十几秒（实测最长 15 秒，与被测代码无关），所以只有这一步放宽；真正卡死仍会超时报错。
					if (orderly && !recorder.GrantOne(40000ms) && error.empty()) error = "exit round did not complete";
					(void)input.PublishControlWake();
					recorder.SetFreeRun(true);
					for (unsigned attempt = 0; !recorder.WaitExited(100ms); ++attempt)
					{
						if (attempt > 100) { if (error.empty()) error = "draw thread did not exit"; break; }
						(void)input.PublishControlWake();
					}
					if (recorder.State() != ThreadState::Exited)
					{
						// 绘制线程卡死时不能析构夹具；直接结束自检进程并报告。
						std::fprintf(stderr, "[HapticTrace] FATAL draw thread hung: %s\n", error.c_str());
						ExitProcess(3);
					}
					drawThread.join();
					const auto lines = recorder.Lines();
					bool sawB21 = false;
					for (auto i = (std::min)(exitStart, noB21From); i < lines.size(); ++i) sawB21 |= lines[i].find("B21 Stop") != std::string::npos;
					if (error.empty() && expectRunException != !sawB21)
						error = expectRunException ? "B21 ran after a Run exception" : "exit did not reach B21";
					if (error.empty() && expectRunException != runThrew)
						error = expectRunException ? "Run did not throw the injected fault" : "Run threw unexpectedly: " + runError;
					if (error.empty() && expectRunException && runError != "Draw3 debug fatal injected from settings")
						error = "Run threw a different exception: " + runError;
				}
				recorder.EndScenario();
				if (error.empty() && recorder.Anomalies()) error = "unpaired trace results (see '-> ?' lines)";
				window.DetachExternal();
				if (primary) DestroyWindow(primary);
				if (auxiliary) DestroyWindow(auxiliary);
				primary = auxiliary = nullptr;
				activeFixture = nullptr;
			}

			// —— 步骤 ——（countSections=false：轮数不定的过渡步，期望无轨迹行）
			void Step(const char* name, bool countSections = true)
			{
				char text[96]{};
				std::snprintf(text, sizeof(text), "%u %s", ++stepIndex, name);
				recorder.BeginStep(text, countSections);
				stepStartSeq = recorder.Seq();
				stepLineStart = recorder.LineCount();
			}
			// 本步（自 Step 起）是否有包含 text 的轨迹行。
			bool StepHas(std::string_view text) const
			{
				const auto lines = recorder.Lines();
				for (auto i = stepLineStart; i < lines.size(); ++i)
					if (lines[i].find(text) != std::string::npos) return true;
				return false;
			}
			template <typename Receipt>
			bool Run(Receipt&& receipt, unsigned k = 1)
			{
				if (!error.empty()) return false;
				std::string failure;
				if (!recorder.RunUntil(stepStartSeq, std::forward<Receipt>(receipt), k, failure))
				{
					error = "step " + std::to_string(stepIndex) + ": " + failure;
					return false;
				}
				return true;
			}
			bool RunSections(unsigned k = 1)
			{
				return Run([](const RecordedEvent& event) { return event.event.point == TracePoint::Section; }, k);
			}
			// 不注入，只再放行 k 个触觉段。
			bool Next(unsigned k = 1)
			{
				Step("next");
				return RunSections(k);
			}

			POINT Screen(POINT client) const { return { kWindowOrigin.x + client.x, kWindowOrigin.y + client.y }; }

			// Pointer 消息（J1）：同步经原 WndProc。
			void PointerMessage(UINT message, std::uint32_t pointer, std::uint32_t cursor, POINT client,
				WORD flags, bool inContact = false, bool eraserHint = false, bool cancelled = false)
			{
				const std::uint32_t id = kTestPointerIdBase + pointer;
				{
					std::scoped_lock lock(Pointers().mutex);
					auto& entry = Pointers().entries[id];
					entry.type = PT_PEN;
					entry.penInfoKnown = true;
					entry.cursorId = cursor;
					entry.screenPosition = Screen(client);
					entry.inContact = inContact;
					entry.eraserHint = eraserHint;
					entry.cancelled = cancelled;
				}
				const POINT screen = Screen(client);
				SendMessageW(primary, message, MAKEWPARAM(static_cast<WORD>(id), flags),
					MAKELPARAM(static_cast<SHORT>(screen.x), static_cast<SHORT>(screen.y)));
			}
			// 笔进入并悬停（Enter）：回执为其后第一个触觉段。
			bool Enter(std::uint32_t pointer = 1, std::uint32_t cursor = 7, POINT at = { 100, 100 }, bool eraserHint = false)
			{
				Step("enter");
				PointerMessage(WM_POINTERENTER, pointer, cursor, at, POINTER_MESSAGE_FLAG_NEW | POINTER_MESSAGE_FLAG_INRANGE, false, eraserHint);
				return RunSections(1);
			}
			bool PointerOnly(const char* name, UINT message, std::uint32_t pointer, std::uint32_t cursor, POINT at, WORD flags,
				bool inContact = false, bool cancelled = false)
			{
				Step(name);
				PointerMessage(message, pointer, cursor, at, flags, inContact, false, cancelled);
				return RunSections(1);
			}
			bool WindowMessage(const char* name, UINT message, WPARAM wParam, LPARAM lParam = 0)
			{
				Step(name);
				SendMessageW(primary, message, wParam, lParam);
				return RunSections(1);
			}

			ContactSnapshot Snapshot(ContactPhase phase, std::uint32_t cid, POINT at, SpeedEraser::SourceRecognition recognition, bool inverted) const
			{
				ContactSnapshot snapshot;
				snapshot.position = { static_cast<float>(at.x), static_cast<float>(at.y) };
				LARGE_INTEGER qpc{};
				QueryPerformanceCounter(&qpc);
				snapshot.qpc = qpc.QuadPart;
				snapshot.phase = phase;
				snapshot.pressure = 0.5f;
				snapshot.isInvertedCursor = inverted;
				snapshot.source.kind = SpeedEraser::SourceKind::IntegratedPen;
				snapshot.source.recognition = recognition;
				snapshot.source.contextId = 1;
				snapshot.source.cursorId = cid;
				snapshot.source.generation = 1;
				return snapshot;
			}
			// RTS Down（J2）：回执为该接触的最终路由判定，之后 k 段。
			bool Down(std::uint32_t cid = 7, POINT at = { 100, 100 }, unsigned k = 2,
				SpeedEraser::SourceRecognition recognition = SpeedEraser::SourceRecognition::PointerCursor, bool inverted = false,
				const char* receipt = "stroke")
			{
				Step("down");
				if (!input.PublishDown(1, cid, InputDeviceType::Pen, Snapshot(ContactPhase::Down, cid, at, recognition, inverted)))
				{
					error = "PublishDown rejected";
					return false;
				}
				const std::string expected = receipt;
				return Run([cid, expected](const RecordedEvent& event)
				{
					return event.event.point == TracePoint::Route && event.event.a == cid && event.text == expected;
				}, k);
			}
			bool Move(std::uint32_t cid, POINT at, SpeedEraser::SourceRecognition recognition = SpeedEraser::SourceRecognition::PointerCursor, unsigned k = 1)
			{
				Step("move");
				if (!input.PublishMove(1, cid, Snapshot(ContactPhase::Move, cid, at, recognition, false))) { error = "PublishMove rejected"; return false; }
				return Run([cid](const RecordedEvent& event)
				{
					return event.event.point == TracePoint::Consume && event.event.a == cid &&
						event.event.b == static_cast<std::uint32_t>(ContactPhase::Move);
				}, k);
			}
			bool Up(std::uint32_t cid = 7, POINT at = { 100, 100 }, bool cancelled = false, unsigned k = 1)
			{
				Step(cancelled ? "cancel" : "up");
				const auto snapshot = Snapshot(cancelled ? ContactPhase::Cancelled : ContactPhase::Up, cid, at,
					SpeedEraser::SourceRecognition::PointerCursor, false);
				const bool published = cancelled ? input.PublishCancelled(1, cid, snapshot) : input.PublishUp(1, cid, snapshot);
				if (!published) { error = "PublishUp rejected"; return false; }
				// 回执：该接触退休（普通 Up 与取消都在同帧退休）。
				return Run([cid](const RecordedEvent& event) { return event.event.point == TracePoint::Retire && event.event.a == cid; }, k);
			}
			// 桥接状态（G1）：在绘制线程的控制唤醒中应用。
			bool Bridge(const char* name, std::function<void(DrawingController&)> op, unsigned k = 1)
			{
				Step(name);
				{
					std::scoped_lock lock(bridgeMutex);
					bridgeOps.push_back(std::move(op));
				}
				(void)input.PublishControlWake();
				return Run([](const RecordedEvent& event) { return event.event.point == TracePoint::IdleWait && event.event.a == 9; }, k);
			}
			bool Tool(DrawingTool tool) { return Bridge("tool", [this, tool](DrawingController&) { window.SetActiveTool(tool); }); }
			bool Selection(bool on) { return Bridge(on ? "selection on" : "selection off", [this, on](DrawingController&) { window.SetSelectionMode(on); }); }
			bool DrawingHaptics(bool on) { return Bridge(on ? "drawing haptics on" : "drawing haptics off", [on](DrawingController& drawing) { drawing.SetDrawingHapticsEnabled(on); }); }
			bool Admission(bool blocked)
			{
				Step(blocked ? "admission close" : "admission open");
				input.SetAdmissionBlocked(blocked);
				return RunSections(1);
			}
			bool ButtonHaptics(bool on)
			{
				Step(on ? "button haptics on" : "button haptics off");
				clicks.SetEnabled(on);
				(void)input.PublishControlWake();
				return RunSections(1);
			}
			// 按钮凭据（C1）：同 Host::PublishHapticClick。wake=false 只发布。
			Haptics::Click MakeClick(const std::string& label, std::uint32_t pointer, std::uint64_t downAt, std::uint64_t activatedAt)
			{
				auto click = std::make_shared<Haptics::ClickSource>();
				click->context = Haptics::ButtonContext(clicks.Run());
				click->pointerId = kTestPointerIdBase + pointer;
				click->downAt = downAt;
				if (activatedAt) click->ActivateAt(activatedAt);
				recorder.LabelClick(click.get(), label);
				keepAlive.push_back(click);
				return click;
			}
			bool PublishClick(const Haptics::Click& click, bool wake = true)
			{
				const bool accepted = clicks.Publish(click, Haptics::ButtonContext(clicks.Run()), recorder.Now());
				if (accepted && wake) (void)input.PublishControlWake();
				return accepted;
			}
			// 发布并等该凭据被取出（播放 / 门禁 / 丢弃）。
			bool Click(const std::string& label, std::uint32_t pointer = 101, unsigned k = 1)
			{
				Step(("click " + label).c_str());
				const auto now = recorder.Now();
				auto click = MakeClick(label, pointer, now, now);
				if (!PublishClick(click)) { error = "click publish rejected"; return false; }
				const void* source = click.get();
				return Run([source](const RecordedEvent& event)
				{
					return event.event.point == TracePoint::ClickTake && event.event.object == source;
				}, k);
			}
			bool Advance(std::uint64_t ms)
			{
				Step(("advance " + std::to_string(ms)).c_str());
				recorder.AdvanceClock(ms);
				return true;
			}
			bool Wake(unsigned k = 1)
			{
				Step("wake");
				(void)input.PublishControlWake();
				return RunSections(k);
			}
			// 悬停层（E2b）：启用接缝。INKEYS_HAPTIC_TRACE_HOVER_CANVAS=1 时层命中恒为 Canvas（即 E2a 行为，用于白名单对照）。
			void HoverSeam(std::vector<RECT> controls)
			{
				char value[4]{};
				const bool canvas = GetEnvironmentVariableA("INKEYS_HAPTIC_TRACE_HOVER_CANVAS", value, sizeof(value)) && value[0] == '1';
				recorder.EnableHoverSeam(canvas);
				recorder.SetHoverControls(std::move(controls));
			}
			// RTS 空中包（可信悬停样本）：经 RTS 侧 sink 发布，回执为其后第一个触觉段。
			// run=false：只发布不唤醒、不开新步。qpc 非 0：以该时间戳发布（模拟迟到的 Down 之前样本）。
			bool Hover(std::uint32_t cursor, POINT at, bool trusted = true, bool run = true, std::int64_t qpcOverride = 0)
			{
				char name[48]{};
				std::snprintf(name, sizeof(name), "%s %ld,%ld%s", trusted ? "hover" : "untrusted hover", at.x, at.y, qpcOverride ? " (stale qpc)" : "");
				if (run) Step(name);
				DrawingCursorSample sample;
				sample.x = static_cast<float>(at.x);
				sample.y = static_cast<float>(at.y);
				sample.valid = true;
				LARGE_INTEGER qpc{};
				QueryPerformanceCounter(&qpc);
				sample.qpc = qpcOverride ? qpcOverride : qpc.QuadPart;
				if (trusted)
				{
					sample.source = Snapshot(ContactPhase::Move, cursor, at, SpeedEraser::SourceRecognition::PointerCursor, false).source;
					static_cast<DrawingCursorEventSink&>(window).PublishPenCursorSampleForContact(sample, 0);
				}
				else window.PublishPenCursorSample(sample); // 来源未知（RTS 模式 WndProc 样本），只沿用来源
				if (!run) return true;
				(void)input.PublishControlWake();
				return RunSections(1);
			}
			// 静止笔下上层控件上屏 / 撤下：改变上层提交键并唤醒。
			bool Controls(const char* name, std::vector<RECT> controls)
			{
				Step(name);
				recorder.SetHoverControls(std::move(controls));
				(void)input.PublishControlWake();
				return RunSections(1);
			}
		};

		LRESULT CALLBACK FixtureWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
		{
			if (activeFixture && window == activeFixture->primary)
				return activeFixture->window.HandleExternalMessage(window, message, wParam, lParam);
			return DefWindowProcW(window, message, wParam, lParam);
		}

		// —— 场景（可达性表 §5、§9）——
		struct Scenario
		{
			const char* id;
			ScenarioOptions options;
			bool (*run)(Fixture&);
			bool looseLoops = false; // 连续发布的两个输入可能落在同一轮或相邻两轮，只比较事件顺序与结果
		};

		bool S1(Fixture& f) { return f.Enter(); }
		bool S2(Fixture& f) { return f.Enter() && f.Down(); }
		bool S3(Fixture& f) { return f.Enter() && f.Down() && f.Up(); }
		bool S4(Fixture& f) { return f.Enter() && f.Down() && f.Up() && f.Down() && f.Up(); }
		bool S5(Fixture& f) { return f.Enter() && f.Tool(DrawingTool::Highlighter); }
		bool S6(Fixture& f) { return f.Enter() && f.Down() && f.Tool(DrawingTool::Highlighter) && f.Up() && f.Next(); }
		bool C2(Fixture& f) { return f.Enter() && f.Down() && f.Up() && f.Tool(DrawingTool::Highlighter); }
		bool S7a(Fixture& f) { return f.Enter() && f.Selection(true) && f.Next(); }
		bool S7b(Fixture& f) { return f.Enter() && f.Tool(DrawingTool::Laser) && f.Next(); }
		bool S7c(Fixture& f) { return f.Enter() && f.WindowMessage("hide", WM_SHOWWINDOW, FALSE); }
		bool S7d(Fixture& f) { return f.Enter() && f.Admission(true) && f.Next(); }
		bool S8(Fixture& f) { return f.Enter() && f.Click("c1", 201) && f.Selection(true) && f.Enter(1, 7); }
		bool S9(Fixture& f) { return f.Enter() && f.DrawingHaptics(false); }
		bool S10(Fixture& f) { return f.Enter() && f.DrawingHaptics(false) && f.DrawingHaptics(true); }
		bool S11(Fixture& f) { return f.Click("c1", 201) && f.ButtonHaptics(false); }
		bool S12a(Fixture& f) { return f.Enter() && f.PointerOnly("leave", WM_POINTERLEAVE, 1, 7, { 100, 100 }, 0); }
		bool S12b(Fixture& f) { return f.Enter() && f.WindowMessage("capture changed", WM_POINTERCAPTURECHANGED, 0); }
		bool S12c(Fixture& f) { return f.Enter() && f.WindowMessage("cancel mode", WM_CANCELMODE, 0); }
		bool S13(Fixture& f) { return f.Click("c1", 201) && f.Admission(true); }
		bool S15(Fixture& f) { return f.Click("c1", 201) && f.Advance(260) && f.Wake(); }
		bool S17(Fixture& f) { return f.Enter() && f.Click("c1", 201) && f.Down(); }
		bool S18a(Fixture& f) { return f.Enter() && f.Down() && f.Click("c1", 201); }
		bool S19(Fixture& f)
		{
			f.Step("two clicks one wake");
			const auto now = f.recorder.Now();
			auto first = f.MakeClick("c1", 201, now, now);
			auto second = f.MakeClick("c2", 202, now, now);
			if (!f.PublishClick(first, false) || !f.PublishClick(second, true)) { f.error = "publish"; return false; }
			const void* source = second.get();
			return f.Run([source](const RecordedEvent& event) { return event.event.point == TracePoint::ClickTake && event.event.object == source; });
		}
		bool S20(Fixture& f)
		{
			f.Step("click published without wake");
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now, now);
			if (!f.PublishClick(click, false)) { f.error = "publish"; return false; }
			if (!f.Advance(240)) return false;
			f.Step("release at +240");
			(void)f.input.PublishControlWake();
			const void* source = click.get();
			return f.Run([source](const RecordedEvent& event) { return event.event.point == TracePoint::ClickTake && event.event.object == source; })
				&& f.Advance(15) && f.Wake();
		}
		bool S21a(Fixture& f)
		{
			f.Step("click revoked before take");
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now, now);
			if (!f.PublishClick(click, false)) { f.error = "publish"; return false; }
			click->RevokeHard();
			(void)f.input.PublishControlWake();
			return f.RunSections(1);
		}
		bool S21b(Fixture& f)
		{
			if (!f.Click("c1", 201)) return false;
			f.Step("revoke after play");
			f.keepAlive.back()->RevokeHard();
			(void)f.input.PublishControlWake();
			return f.RunSections(1);
		}
		bool S21c(Fixture& f)
		{
			f.Step("publish revoked click");
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now, now);
			click->RevokeHard();
			if (f.PublishClick(click)) { f.error = "revoked click accepted"; return false; }
			return f.RunSections(1);
		}
		bool S22a(Fixture& f)
		{
			if (!f.Click("c1", 201)) return false;
			f.Step("mailbox stop");
			f.clicks.Stop();
			(void)f.input.PublishControlWake();
			return f.RunSections(1);
		}
		bool S23(Fixture& f) { return f.Enter() && f.Down(); }
		bool S25a(Fixture& f) { return f.Enter(1, 7, { 100, 100 }, true); }
		bool S25b(Fixture& f) { return f.Enter() && f.Down(7, { 100, 100 }, 2, SpeedEraser::SourceRecognition::PointerCursor, true); }
		bool S26(Fixture& f) { return f.Enter() && f.Down() && f.Down(8, { 200, 150 }, 2) && f.Next(); }
		bool S28(Fixture& f)
		{
			return f.Down(7, { 100, 100 }, 1) &&
				f.PointerOnly("pointer down", WM_POINTERDOWN, 1, 7, { 100, 100 },
					POINTER_MESSAGE_FLAG_NEW | POINTER_MESSAGE_FLAG_INRANGE | POINTER_MESSAGE_FLAG_INCONTACT, true) &&
				f.Next();
		}
		bool S29(Fixture& f) { return f.Enter() && f.Down() && f.Up(7, { 100, 100 }, true) && f.Next(); }
		bool S30(Fixture& f) { return S26(f) && f.Up(7); }
		bool S31(Fixture& f) { return f.Enter() && f.Down() && f.Move(7, { 120, 110 }, SpeedEraser::SourceRecognition::Conflict, 2); }
		bool S31b(Fixture& f) { return f.Enter() && f.Down(7, { 100, 100 }, 2, SpeedEraser::SourceRecognition::Unknown); }
		bool S34a(Fixture& f) { return f.Enter() && f.Admission(true) && f.Down(7, { 100, 100 }, 1, SpeedEraser::SourceRecognition::PointerCursor, false, "admission-rejected"); }
		bool S36(Fixture& f) { return f.Enter() && f.Click("c1", 201); }
		bool S37(Fixture& f) { return f.DrawingHaptics(false) && f.Enter(); }
		bool S40(Fixture& f) { return f.Enter() && f.Click("c1", 201) && f.Advance(260) && f.Wake() && f.Down(); }
		bool C7(Fixture& f) { f.recorder.FailNextAttach(kTestPointerIdBase + 1); return f.Enter(); }
		bool C8a(Fixture& f) { f.recorder.FailNextAttach(kTestPointerIdBase + 201); return f.Click("c1", 201); }
		bool C8b(Fixture& f) { f.recorder.FailNextSend(); return f.Click("c1", 201); }
		bool X6a(Fixture& f)
		{
			// 合成变化失败（返回边界注入，截止于该轮 continue）：先有真实合成变化请求。
			f.recorder.ArmInject(Haptics::TraceInject::CompositionChange);
			f.Step("composition change failure with click");
			SendMessageW(f.primary, WM_DWMCOMPOSITIONCHANGED, 0, 0);
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now, now);
			if (!f.PublishClick(click)) { f.error = "publish"; return false; }
			return f.Run([](const RecordedEvent& event) { return event.event.point == TracePoint::Skip && event.text == "composition"; }, 0) && f.Next();
		}
		bool X6b(Fixture& f)
		{
			f.recorder.ArmInject(Haptics::TraceInject::ManualCanvas);
			f.Step("manual canvas failure with click");
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now, now);
			if (!f.PublishClick(click)) { f.error = "publish"; return false; }
			return f.Run([](const RecordedEvent& event) { return event.event.point == TracePoint::Skip && event.text == "manual"; }, 0) && f.Next();
		}
		bool X7a(Fixture& f)
		{
			// 帧延迟熔断只在活动帧守卫内（需有活动接触）。
			if (!f.Enter() || !f.Down()) return false;
			f.recorder.ArmInject(Haptics::TraceInject::LatencyTripped);
			f.Step("latency trip during stroke");
			(void)f.input.PublishControlWake();
			return f.Run([](const RecordedEvent& event) { return event.event.point == TracePoint::Skip && event.text == "latency"; }, 0) && f.Next();
		}
		bool X7b(Fixture& f)
		{
			if (!f.Enter() || !f.Down()) return false;
			f.recorder.ArmInject(Haptics::TraceInject::UlwFailed);
			f.Step("ulw failure during stroke");
			(void)f.input.PublishControlWake();
			return f.Run([](const RecordedEvent& event) { return event.event.point == TracePoint::Skip && event.text == "ulw"; }, 0) && f.Next();
		}

		// —— 第二批：等待 / 泵 / 隔离 / 期限边界 / 交错 ——
		bool ClickTakenOrDropped(const RecordedEvent& event) { return event.event.point == TracePoint::ClickTake && (event.event.object || event.event.a); }

		// S14 / X1：泵内发布 Click 并推进时钟（泵回调在绘制线程，§9.8 例外）；泵先返回 true 一次再返回 false。
		bool S14(Fixture& f)
		{
			f.Step("pump with click");
			f.pumpRemaining = 1;
			bool published = false;
			f.pumpAction = [&f, &published]
			{
				const auto now = f.recorder.Now();
				auto click = f.MakeClick("c1", 201, now, now);
				published = f.PublishClick(click);
			};
			f.environmentPending.store(true, std::memory_order_release);
			(void)f.input.PublishControlWake();
			if (!f.Run([](const RecordedEvent& event) { return event.event.point == TracePoint::Skip && event.text == "pump"; }, 0)) return false;
			if (!published) { f.error = "publish during pump rejected"; return false; }
			if (!f.Advance(300)) return false;
			f.Step("pump ends");
			(void)f.input.PublishControlWake();
			// 回执为泵结束后的首个触觉段（E0/E1 中 Click 即在此段取出 / 丢弃；E2a W3 已在泵步内播放）。
			return f.RunSections(1);
		}
		// X2：泵直接返回 false，且有未被 seal 消费的准入代际（泵内关闭准入）。
		bool X2(Fixture& f)
		{
			if (!f.Enter()) return false;
			f.Step("pump returns false after admission change");
			f.pumpRemaining = 0;
			f.pumpAction = [&f] { f.input.SetAdmissionBlocked(true); };
			f.environmentPending.store(true, std::memory_order_release);
			(void)f.input.PublishControlWake();
			return f.Run([](const RecordedEvent& event) { return event.event.point == TracePoint::Seal; }, 1);
		}
		// C9：泵期间 Pointer 范围请求，泵结束后才被触觉段取走。泵回调内设分支屏障，由测试线程（窗口线程）发送消息。
		bool C9(Fixture& f)
		{
			f.Step("pump with pointer enter");
			f.pumpRemaining = 2;
			f.pumpAction = [&f] { f.recorder.Mark({ .point = TracePoint::IdleWait, .a = 7 }); };
			f.recorder.ArmBarrier(TracePoint::IdleWait, 7);
			f.environmentPending.store(true, std::memory_order_release);
			(void)f.input.PublishControlWake();
			if (!f.recorder.GrantUntilBarrier(10)) { f.recorder.ReleaseBarrier(); f.error = "pump barrier not reached"; return false; }
			f.PointerMessage(WM_POINTERENTER, 1, 7, { 100, 100 }, POINTER_MESSAGE_FLAG_NEW | POINTER_MESSAGE_FLAG_INRANGE);
			f.recorder.ReleaseBarrier();
			return f.Run([](const RecordedEvent& event) { return event.event.point == TracePoint::PointerTake; }, 1);
		}
		// S07e：书写中关闭准入 → seal 收尾并隔离仍按下的物理接触；重开后隔离门禁仍在，Click 被拦；抬笔后解除。
		bool S7e(Fixture& f)
		{
			if (!f.Enter() || !f.Down() || !f.Admission(true) || !f.Next(2) || !f.Admission(false)) return false;
			if (!f.input.HasQuarantinedContacts()) { f.error = "contact not quarantined after seal"; return false; }
			if (!f.Click("c1", 201)) return false;
			f.Step("physical up releases quarantine");
			if (!f.input.PublishUp(1, 7, f.Snapshot(ContactPhase::Up, 7, { 100, 100 }, SpeedEraser::SourceRecognition::PointerCursor, false)))
			{ f.error = "PublishUp rejected"; return false; }
			if (!f.RunSections(2)) return false;
			if (f.input.HasQuarantinedContacts()) { f.error = "quarantine not released"; return false; }
			return f.Click("c2", 202);
		}
		// S18b：停点处同时发布 Up 与 Click：本轮触觉段时 Up 尚未消费，Click 被门禁拦下。
		bool S18b(Fixture& f)
		{
			if (!f.Enter() || !f.Down()) return false;
			f.Step("up and click before the section");
			if (!f.input.PublishUp(1, 7, f.Snapshot(ContactPhase::Up, 7, { 100, 100 }, SpeedEraser::SourceRecognition::PointerCursor, false)))
			{ f.error = "PublishUp rejected"; return false; }
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now, now);
			if (!f.PublishClick(click)) { f.error = "publish"; return false; }
			return f.Run([](const RecordedEvent& event) { return event.event.point == TracePoint::Retire; }, 1);
		}
		// S35a / S18e：Laser 接触（实机 12-12 起为合格笔划，播 InkContinuous）期间 Click 被门禁拦下。
		bool S35a(Fixture& f) { return f.Tool(DrawingTool::Laser) && f.Enter() && f.Down() && f.Click("c1", 201); }
		// S35b：Laser 抬笔退休后 Click 正常；之后切回 Pen 落笔。
		bool S35b(Fixture& f)
		{
			return f.Tool(DrawingTool::Laser) && f.Enter() && f.Down() && f.Up() && f.Click("c1", 201) &&
				f.Tool(DrawingTool::Pen) && f.Down(7, { 120, 120 }, 2);
		}
		// S34c：Selection 模式 Pen Down 被 Selection 消费（不 Begin）。
		bool S34c(Fixture& f)
		{
			if (!f.Enter() || !f.Selection(true) ||
				!f.Down(7, { 100, 100 }, 1, SpeedEraser::SourceRecognition::PointerCursor, false, "canvas-hit")) return false;
			// Selection 消费的接触不建笔、无退休回执；直接证据：DiscardUntilTerminal 使其隔离直至真实终态。
			if (!f.input.HasQuarantinedContacts()) { f.error = "selection-consumed pen not quarantined"; return false; }
			f.Step("up");
			if (!f.input.PublishUp(1, 7, f.Snapshot(ContactPhase::Up, 7, { 100, 100 }, SpeedEraser::SourceRecognition::PointerCursor, false)))
			{ f.error = "PublishUp rejected"; return false; }
			if (!f.RunSections(2)) return false;
			if (f.input.HasQuarantinedContacts()) { f.error = "selection quarantine not released"; return false; }
			return true;
		}
		// C04：无触点、无隔离的 Selection 下 Click 正常播放。
		bool C4(Fixture& f) { return f.Selection(true) && f.Click("c1", 201); }
		// S31c / N4：同 cursor、新 pointerId 的范围（不中途 Leave）：B8（代际不符）→ B9 → B11。
		bool S31c(Fixture& f)
		{
			return f.Enter() && f.Down() &&
				f.PointerOnly("new pointer same cursor", WM_POINTERENTER, 2, 7, { 100, 100 }, POINTER_MESSAGE_FLAG_NEW | POINTER_MESSAGE_FLAG_INRANGE) &&
				f.Next();
		}
		// S30b：新范围实际绑定后再交付原接触终态。
		bool S30b(Fixture& f) { return S31c(f) && f.Up(7) && f.Next(); }
		// W1-a：Click 播放后无范围的 Down（未匹配 Begin → B2）。
		bool W1a(Fixture& f) { return f.Click("c1", 201) && f.Down(7, { 100, 100 }, 2); }
		// W1-b：Click 播放后新范围请求（B9 截断）。
		bool W1b(Fixture& f) { return f.Click("c1", 201) && f.Enter(); }
		// W5-a：同笔 Click 在后续轮次到达；首项 Attach 失败时已有第二项待发。
		bool W5a(Fixture& f) { return f.Click("c1", 201) && f.Click("c2", 201); }
		bool W5b(Fixture& f)
		{
			f.recorder.FailNextAttach(kTestPointerIdBase + 201);
			f.Step("first attach fails with second pending");
			const auto now = f.recorder.Now();
			auto first = f.MakeClick("c1", 201, now, now);
			auto second = f.MakeClick("c2", 202, now, now);
			if (!f.PublishClick(first, false) || !f.PublishClick(second, true)) { f.error = "publish"; return false; }
			const void* source = second.get();
			return f.Run([source](const RecordedEvent& event) { return event.event.point == TracePoint::ClickTake && event.event.object == source; });
		}
		// S19b：激活序与槽序相反。
		bool S19b(Fixture& f)
		{
			f.Step("activation order opposite to slot order");
			const auto now = f.recorder.Now();
			auto earlier = f.MakeClick("early", 202, now, now);
			f.recorder.AdvanceClock(5);
			auto later = f.MakeClick("late", 201, now, now + 5);
			// 后激活者先占槽 0，先激活者在槽 1。
			if (!f.PublishClick(later, false) || !f.PublishClick(earlier, true)) { f.error = "publish"; return false; }
			const void* source = earlier.get();
			return f.Run([source](const RecordedEvent& event) { return event.event.point == TracePoint::ClickTake && event.event.object == source; });
		}
		// W6：250ms 包含边界（激活起算）与延迟消费后的解绑时点；5000ms 接触期限。
		bool W6a(Fixture& f) { return f.Click("c1", 201) && f.Advance(250) && f.Wake() && f.Advance(1) && f.Wake(); }
		bool W6b(Fixture& f)
		{
			f.Step("delayed consume at +200");
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now, now);
			if (!f.PublishClick(click, false)) { f.error = "publish"; return false; }
			f.recorder.AdvanceClock(200);
			(void)f.input.PublishControlWake();
			const void* source = click.get();
			return f.Run([source](const RecordedEvent& event) { return event.event.point == TracePoint::ClickTake && event.event.object == source; })
				&& f.Advance(40) && f.Wake() && f.Advance(20) && f.Wake();
		}
		bool W6c(Fixture& f)
		{
			f.Step("contact lifetime boundary 5000");
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now - 5000, now);
			if (!f.PublishClick(click)) { f.error = "publish at contact boundary rejected"; return false; }
			const void* source = click.get();
			return f.Run([source](const RecordedEvent& event) { return event.event.point == TracePoint::ClickTake && event.event.object == source; });
		}
		bool W6d(Fixture& f)
		{
			f.Step("contact lifetime expires before take");
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now - 4990, now);
			if (!f.PublishClick(click, false)) { f.error = "publish"; return false; }
			f.recorder.AdvanceClock(11);
			(void)f.input.PublishControlWake();
			return f.Run(ClickTakenOrDropped);
		}
		// N3：按钮开关关后重开；已排队旧凭据；绘制开关变化不截断独立 Click。
		bool N3a(Fixture& f) { return f.Click("c1", 201) && f.ButtonHaptics(false) && f.ButtonHaptics(true) && f.Click("c2", 201); }
		bool N3b(Fixture& f)
		{
			f.Step("queued click then buttons off");
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now, now);
			if (!f.PublishClick(click, false)) { f.error = "publish"; return false; }
			f.clicks.SetEnabled(false);
			(void)f.input.PublishControlWake();
			return f.RunSections(1) && f.ButtonHaptics(true) && f.Wake();
		}
		bool N3c(Fixture& f) { return f.Enter() && f.Click("c1", 201) && f.DrawingHaptics(false) && f.DrawingHaptics(true); }
		// Z3a/b：Click 发布于空闲分支 CaptureWakeGeneration 之后、二次 TryDequeue 之前 / 之后、WaitDequeue 之前。
		bool Z3(Fixture& f, std::uint32_t point)
		{
			if (!f.Click("c0", 201) || !f.Advance(260) || !f.Wake()) return false;
			f.Step("reach idle branch", false);
			f.recorder.ArmBarrier(TracePoint::IdleWait, point);
			if (!f.recorder.GrantUntilBarrier(10)) { f.recorder.ReleaseBarrier(); f.error = "barrier not reached"; return false; }
			// 从屏障处起步计段，使轨迹与到达空闲分支前的轮数无关。
			f.Step(point == 3 ? "click between wake capture and second dequeue" : "click right before idle wait");
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 202, now, now);
			const bool published = f.PublishClick(click);
			f.recorder.ReleaseBarrier();
			if (!published) { f.error = "publish"; return false; }
			const void* source = click.get();
			return f.Run([source](const RecordedEvent& event) { return event.event.point == TracePoint::ClickTake && event.event.object == source; });
		}
		bool Z3a(Fixture& f) { return Z3(f, 3); }
		bool Z3b(Fixture& f) { return Z3(f, 0); }
		// N4：B10。同范围 Down 使请求可复用；在 M13 Take 之后、candidate 复查之前（锁外屏障）由窗口线程真实 Leave，
		// 代际变化使 candidate 为假而 reuseBinding 为真。
		// S32：掌触打断书写（enabled、非并行书写）；识别窗内发布大面积 Touch，笔划经 finishInterrupted 收尾（B20）。
		bool S32(Fixture& f)
		{
			if (!f.Bridge("palm eraser on", [&f](DrawingController& drawing)
			{
				// 掌触门槛需要显示标尺；隐藏夹具用 DIP 估算回退（100×100 DIP 门槛）。
				SpeedEraser::DisplayScale display = f.window.SpeedEraserDisplayScaleSnapshot();
				display.monitor = 1;
				display.pixelWidth = kWidth;
				display.pixelHeight = kHeight;
				display.dipPerPixelX = display.dipPerPixelY = 1.0;
				f.window.SetSpeedEraserDisplayScale(display);
				PalmEraser::Settings palm;
				palm.enabled = true;
				palm.parallelWriting = false;
				drawing.SetPalmEraserOptions(palm);
			})) return false;
			if (!f.Enter() || !f.Down()) return false;
			f.Step("palm touch");
			auto touch = f.Snapshot(ContactPhase::Down, 31, { 200, 160 }, SpeedEraser::SourceRecognition::Unknown, false);
			touch.source = {};
			touch.source.kind = SpeedEraser::SourceKind::Touch;
			touch.contactSize = touch.rawContactSize = { 220.0f, 220.0f };
			touch.contactAreaUnits = SpeedEraser::ContactAreaUnits::CanvasPixels;
			f.window.NotifyTouchContactBegin();
			if (!f.input.PublishDown(2, 31, InputDeviceType::Touch, touch)) { f.error = "touch PublishDown rejected"; return false; }
			return f.Run([](const RecordedEvent& event) { return event.event.point == TracePoint::Retire && event.event.a == 7; }, 2);
		}
		// X9：Run 异常出口（已有调试致命注入）：异常路径无触觉调用，正常尾部 B21 不执行（Host 的 Shutdown 不在本夹具，代码审查）。
		bool X9(Fixture& f)
		{
			if (!f.Enter() || !f.Down()) return false;
			f.Step("debug fatal during stroke", false);
			f.expectRunException = true;
			f.noB21From = f.recorder.LineCount();
			Inkeys::Fatal::RequestDraw3DebugFault();
			(void)f.input.PublishControlWake();
			f.recorder.GrantNoWait();
			if (!f.recorder.WaitExited(5000ms)) { f.error = "debug fault did not end Run"; return false; }
			return true;
		}
		bool N4(Fixture& f)
		{
			if (!f.Enter()) return false;
			f.Step("down with leave between take and candidate");
			f.recorder.ArmBarrier(TracePoint::PointerTake, kTestPointerIdBase + 1);
			if (!f.input.PublishDown(1, 7, InputDeviceType::Pen, f.Snapshot(ContactPhase::Down, 7, { 100, 100 },
				SpeedEraser::SourceRecognition::PointerCursor, false))) { f.recorder.ReleaseBarrier(); f.error = "PublishDown rejected"; return false; }
			if (!f.recorder.GrantUntilBarrier(10)) { f.recorder.ReleaseBarrier(); f.error = "take barrier not reached"; return false; }
			f.PointerMessage(WM_POINTERLEAVE, 1, 7, { 100, 100 }, 0);
			f.recorder.ReleaseBarrier();
			return f.RunSections(2) && f.Next();
		}

		// —— 第三批（E0 审核 r1 补充）——
		bool ClickTakeOf(const RecordedEvent& event, const void* source) { return event.event.point == TracePoint::ClickTake && event.event.object == source; }
		// W5c：首项发送失败且第二项已排队。
		bool W5c(Fixture& f)
		{
			f.recorder.FailNextSend();
			f.Step("first send fails with second pending");
			const auto now = f.recorder.Now();
			auto first = f.MakeClick("c1", 201, now, now);
			auto second = f.MakeClick("c2", 202, now, now);
			if (!f.PublishClick(first, false) || !f.PublishClick(second, true)) { f.error = "publish"; return false; }
			const void* source = second.get();
			return f.Run([source](const RecordedEvent& event) { return ClickTakeOf(event, source); });
		}
		// Z3c：Click 发布于控制唤醒出队后、ACK 之前 / 之后（ACK 清 pending，Click 由下一轮触觉段取出）。
		bool Z3c(Fixture& f, std::uint32_t acked)
		{
			if (!f.Click("c0", 201) || !f.Advance(260) || !f.Wake()) return false;
			f.Step("reach control dequeue", false);
			f.recorder.ArmBarrier(TracePoint::Route, acked);
			(void)f.input.PublishControlWake();
			if (!f.recorder.GrantUntilBarrier(10)) { f.recorder.ReleaseBarrier(); f.error = "control barrier not reached"; return false; }
			f.Step(acked ? "click after control ack" : "click before control ack");
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 202, now, now);
			const bool published = f.PublishClick(click);
			f.recorder.ReleaseBarrier();
			if (!published) { f.error = "publish"; return false; }
			const void* source = click.get();
			return f.Run([source](const RecordedEvent& event) { return ClickTakeOf(event, source); });
		}
		bool Z3cBefore(Fixture& f) { return Z3c(f, 0); }
		bool Z3cAfter(Fixture& f) { return Z3c(f, 1); }
		// N5：画布调试可视化模式下 Pen Down 只登记为探测接触（不 Begin）。
		bool N5(Fixture& f)
		{
			if (!f.Bridge("canvas debug visual on", [](DrawingController& drawing) { drawing.SetCanvasDebugOptions(true, true); }) ||
				!f.Enter() || !f.Down(7, { 100, 100 }, 1, SpeedEraser::SourceRecognition::PointerCursor, false, "debug-probe")) return false;
			f.Step("up");
			if (!f.input.PublishUp(1, 7, f.Snapshot(ContactPhase::Up, 7, { 100, 100 }, SpeedEraser::SourceRecognition::PointerCursor, false)))
			{ f.error = "PublishUp rejected"; return false; }
			return f.RunSections(2);
		}
		// N2：RTS 模式 WndProc 查询到取消（WC:3748-3751）→ 范围清除 → B8。
		bool N2(Fixture& f)
		{
			return f.Enter() && f.PointerOnly("pointer cancelled", WM_POINTERUPDATE, 1, 7, { 100, 100 },
				POINTER_MESSAGE_FLAG_INRANGE | POINTER_MESSAGE_FLAG_CANCELED, false, true);
		}
		// X5：设备恢复成功（已有 loseDevice 钩子）：同轮继续，Click 在该轮触觉段服务。
		bool X5(Fixture& f)
		{
			f.Step("device lost then recovered with click");
			f.deviceProbe.loseDevice.store(true);
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now, now);
			if (!f.PublishClick(click)) { f.error = "publish"; return false; }
			const void* source = click.get();
			if (!f.Run([source](const RecordedEvent& event) { return ClickTakeOf(event, source); })) return false;
			// 恢复回执：同一步内先有 recovering，Click 在其后同轮服务（轨迹逐行冻结两者顺序）。
			const auto lines = f.recorder.Lines();
			const bool recovered = std::any_of(lines.begin(), lines.end(), [](const std::string& line) { return line.find("skip recovering") != std::string::npos; });
			if (!recovered) { f.error = "device recovery not observed"; return false; }
			return true;
		}
		// S33 / X3 / X4（Tier A-W）：白板合成失败 → 强制 seal（需活动笔划）→ 重建跳过 → 挂起跳过；挂起期间发布的 Click 不被服务。
		bool S33(Fixture& f)
		{
			if (!f.Enter() || !f.Down()) return false;
			f.Step("whiteboard composition failure");
			f.injectWhiteboardFailure.store(true);
			(void)f.input.PublishControlWake();
			if (!f.Run([](const RecordedEvent& event) { return event.event.point == TracePoint::Skip && event.text == "rebuild"; }, 0)) return false;
			if (!f.recreationRequested.load()) { f.error = "recreation not requested"; return false; }
			f.Step("suspended with click");
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now, now);
			if (!f.PublishClick(click)) { f.error = "publish"; return false; }
			const auto suspended = [](const RecordedEvent& event) { return event.event.point == TracePoint::Skip && event.text == "suspended"; };
			if (!f.Run(suspended, 0)) return false;
			f.Step("still suspended");
			return f.Run(suspended, 0);
		}

		// —— E2a 白名单新增（转移表 §6.7；先在 E1 上录制以确认与 E2a 期望不同）——
		// W1c：保护窗口内匹配的画布 Up 终态（B3）不得截断 Click。绘制震动关闭使该笔不满足抢占条件（#5），
		// 笔划匹配范围、Up 由 End 确认匹配；断言本步 End 为匹配且无 Stop / Detach（E1 在此 B3 Stop）。
		bool W1c(Fixture& f)
		{
			if (!f.DrawingHaptics(false) || !f.Enter() || !f.Click("c1", 201) || !f.Down() || !f.Up()) return false;
			if (!f.StepHas("mb End cid=7 cancelled=0 -> 1")) { f.error = "up did not reach the matched canvas end"; return false; }
			if (f.StepHas(" Stop") || f.StepHas(" Detach")) { f.error = "matched canvas end truncated the protected click"; return false; }
			return f.Next();
		}
		// W4a：Laser 书写中（实机 12-12 起为合格笔划）Click 被门禁拦下，抬笔后播放。
		bool W4a(Fixture& f) { return f.Tool(DrawingTool::Laser) && f.Enter() && f.Down() && f.Click("c1", 201) && f.Up() && f.Next(); }
		// W1d：保护窗口内到达的新范围延后；窗口结束后由仲裁器恢复预设。
		bool W1d(Fixture& f) { return f.Click("c1", 201) && f.Enter() && f.Advance(260) && f.Wake(); }
		// W1e：延后范围被保护窗口内的 seal 作废；到期只解绑、不恢复。
		bool W1e(Fixture& f) { return f.Click("c1", 201) && f.Enter() && f.Admission(true) && f.Admission(false) && f.Advance(260) && f.Wake(); }
		// W6e：保护窗口到期由空闲等待自行唤醒（不发任何外部唤醒）；随后一轮解绑。
		bool W6e(Fixture& f)
		{
			if (!f.Click("c1", 201)) return false;
			// 进入等待前的收尾轮数由帧调度决定，本步不计段数（本步无轨迹行）。
			f.Step("idle wait reaches the protection deadline", false);
			// 逐轮放行直到真实停在空闲等待（立即返回的定时等待不算；Click 后的收尾轮数由帧调度决定）。
			bool waiting = false;
			for (unsigned round = 0; round < 6 && !waiting; ++round)
			{
				if (!f.recorder.WaitStopped(5000ms)) break;
				if (f.recorder.State() == ThreadState::Waiting && f.recorder.StillWaitingFor(50ms)) { waiting = true; break; }
				if (f.recorder.State() == ThreadState::Parked && !f.recorder.GrantOne()) break;
			}
			if (!waiting) { f.error = "draw thread did not enter the idle wait"; return false; }
			// 进入等待时距保护窗口结束 251 ms（手动时钟未推进），等待上限按此换算；已观察 50 ms，余量约 200 ms。
			const auto observed = std::chrono::steady_clock::now();
			f.recorder.AdvanceClock(260);
			if (!f.recorder.WaitParked(3000ms)) { f.error = "idle wait did not end at the haptic deadline"; return false; }
			const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - observed);
			if (elapsed < 100ms || elapsed > 1000ms) { f.error = "idle wait bound is not the protection deadline (" + std::to_string(elapsed.count()) + " ms)"; return false; }
			f.Step("deadline round");
			return f.RunSections(1);
		}

		// —— E2b 悬停层（W7，research/e2b-hover-layer.md §4）。控件矩形 (180,20)–(260,80)；画布点 (100,100)、控件点 (200,50)。——
		const std::vector<RECT> kHoverControl{ RECT{ 180, 20, 260, 80 } };
		// W7a：画布预设 → 悬停移到控件（停止）→ 回画布（恢复）；同坐标样本不重复命中。
		bool W7a(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			return f.Enter() && f.Hover(7, { 100, 100 }) && f.Hover(7, { 200, 50 }) && f.Hover(7, { 200, 50 }) && f.Wake() &&
				f.Hover(7, { 100, 100 }) && f.Down() && f.Up();
		}
		// W7b：先悬停于控件再 Enter（新范围请求不预设）→ 回画布恢复。
		bool W7b(Fixture& f) { f.HoverSeam(kHoverControl); return f.Hover(7, { 200, 50 }) && f.Enter(1, 7, { 200, 50 }) && f.Hover(7, { 100, 100 }); }
		// W7c：悬停于控件时换工具（B15 不预设）→ 回画布按新工具恢复。
		bool W7c(Fixture& f) { f.HoverSeam(kHoverControl); return f.Enter() && f.Hover(7, { 200, 50 }) && f.Tool(DrawingTool::Highlighter) && f.Hover(7, { 100, 100 }); }
		// W7d：悬停于控件时绘制震动关后重开（B15 不预设）→ 回画布恢复。
		bool W7d(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			return f.Enter() && f.Hover(7, { 200, 50 }) && f.DrawingHaptics(false) && f.DrawingHaptics(true) && f.Hover(7, { 100, 100 });
		}
		// W7e：静止笔下控件上屏（停止）、撤下（恢复）；之后的空唤醒不重复命中。
		bool W7e(Fixture& f)
		{
			f.HoverSeam({});
			return f.Enter() && f.Hover(7, { 100, 100 }) && f.Controls("control committed under pen", { RECT{ 80, 80, 120, 120 } }) && f.Wake() &&
				f.Controls("control withdrawn", {}) && f.Wake();
		}
		// W7f（不变断言）：不可信样本（沿用来源）、异笔样本与 Leave 后的旧样本都不改变悬停层。
		bool W7f(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			return f.Enter() && f.Hover(7, { 200, 50 }, false) && f.Hover(9, { 200, 50 }) &&
				f.PointerOnly("leave", WM_POINTERLEAVE, 1, 7, { 100, 100 }, 0) && f.Enter() && f.Wake();
		}
		// W7g（Codex r1）：A 悬停于控件已停止预设，B 笔的可信样本不得恢复 A 的预设；A 回画布才恢复。
		bool W7g(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			return f.Enter() && f.Hover(7, { 200, 50 }) && f.Hover(9, { 100, 100 }) && f.Hover(7, { 100, 100 });
		}
		// W7h（Codex r1）：屏蔽期间在画布书写，Up（B3）之后回画布不恢复预设（同 E2a）。
		bool W7h(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			return f.Enter() && f.Hover(7, { 200, 50 }) && f.Down() && f.Up() && f.Hover(7, { 120, 110 });
		}
		// W8a（Codex r1）：Claimed 通知（接缝，只影响触觉通知）→ B26；Down 之前发布的样本与异笔样本不解除沿用；
		// Up 后同笔首个空中样本解除沿用并重新命中。真实认领由 S16/S38 覆盖。
		bool W8a(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			if (!f.Enter() || !f.Hover(7, { 100, 100 })) return false;
			f.recorder.ArmRouteClaimed();
			return f.Down(7, { 200, 50 }) && f.Hover(7, { 150, 60 }, true, true, 1) && f.Hover(9, { 100, 100 }) && f.Up(7, { 200, 50 }) &&
				f.Hover(7, { 200, 50 }) && f.Hover(7, { 100, 100 });
		}
		// W7i（Codex r2）：A 绑定期间 B 悬停于控件（样本被忽略），随后绑定换到 B：首次预设前补判，B12 只登记绑定。
		bool W7i(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			return f.Enter() && f.Hover(9, { 200, 50 }) && f.Enter(2, 9, { 200, 50 }) && f.Hover(9, { 100, 100 });
		}
		// W7j（Codex r3）：A 的路由沿用（Claimed、Up 后无新样本）期间，B 悬停于控件并进入：B 的样本结束无主的沿用，B12 只登记绑定。
		bool W7j(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			if (!f.Enter() || !f.Hover(7, { 100, 100 })) return false;
			f.recorder.ArmRouteClaimed();
			return f.Down(7, { 200, 50 }) && f.Up(7, { 200, 50 }) && f.Hover(9, { 210, 60 }) && f.Enter(2, 9, { 210, 60 }) &&
				f.Hover(9, { 100, 100 });
		}
		// W7k（Codex r4 附近路径）：A 沿用 Claimed（接缝通知、抬笔后无新样本），选择模式开关解绑并带来 Leave：Leave 结束沿用，
		// 之后 B 的画布样本与 A 的新范围按悬停槽判定（B12 照常预设）。“A 未绑定且仍按住控件”的路径在 Tier A 不可构造
		// （接缝必建真笔划、解绑路径都伴随 Leave），由代码审查覆盖：HoverOnControl 优先看所属笔的沿用。
		bool W7k(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			if (!f.Enter() || !f.Hover(7, { 100, 100 })) return false;
			f.recorder.ArmRouteClaimed();
			return f.Down(7, { 200, 50 }) && f.Up(7, { 200, 50 }) && f.Selection(true) && f.Selection(false) && f.Hover(9, { 100, 100 }) &&
				f.Enter(1, 7, { 200, 50 }) && f.Hover(7, { 100, 100 });
		}
		// W7l（Codex r5）：A 沿用 Claimed 后抬笔，既无 Leave 也无可信样本；A 的非接触范围请求结束沿用，B12 照常预设。
		bool W7l(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			if (!f.Enter() || !f.Hover(7, { 100, 100 })) return false;
			f.recorder.ArmRouteClaimed();
			return f.Down(7, { 200, 50 }) && f.Up(7, { 200, 50 }) && f.Enter(2, 7, { 200, 50 }); // 重新进入（新 pointer、同 cursor）
		}
		// W7m（Codex r7）：Down 之前的样本命中控件，Claimed 抬笔后以新范围重入画布、无新可信样本：沿用结束且旧样本不再采信，B12 照常预设。
		bool W7m(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			if (!f.Enter() || !f.Hover(7, { 200, 50 })) return false;
			f.recorder.ArmRouteClaimed();
			return f.Down(7, { 200, 50 }) && f.Up(7, { 200, 50 }) && f.Enter(2, 7, { 100, 100 }) && f.Wake();
		}
		// W7n（Codex r7）：A 沿用 Claimed 期间 B 进入又离开（全局 Leave），之后 A 的接触中新范围到达：沿用保留，B12 只登记绑定。
		bool W7n(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			if (!f.Enter() || !f.Hover(7, { 100, 100 })) return false;
			f.recorder.ArmRouteClaimed();
			return f.Down(7, { 200, 50 }) && f.Up(7, { 200, 50 }) && f.Enter(2, 9, { 100, 100 }) &&
				f.PointerOnly("leave p2", WM_POINTERLEAVE, 2, 9, { 100, 100 }, 0) &&
				f.PointerOnly("A range in contact", WM_POINTERENTER, 3, 7, { 200, 50 }, POINTER_MESSAGE_FLAG_NEW | POINTER_MESSAGE_FLAG_INRANGE, true);
		}
		// W7o（Codex r8）：A 离开（Leave）与 B 在控件上的可信样本、B 的范围请求在同一触觉段处理：B 的样本照常判定，B12 只登记绑定。
		bool W7o(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			if (!f.Enter() || !f.Hover(7, { 100, 100 })) return false;
			f.Step("A leaves, B hovers the control and enters in one section");
			f.PointerMessage(WM_POINTERLEAVE, 1, 7, { 100, 100 }, 0);
			if (!f.Hover(9, { 200, 50 }, true, false)) return false;
			f.PointerMessage(WM_POINTERENTER, 2, 9, { 200, 50 }, POINTER_MESSAGE_FLAG_NEW | POINTER_MESSAGE_FLAG_INRANGE);
			return f.RunSections(1);
		}
		// W7p（Codex r9）：A 在控件上的样本发布后未及读取就 Leave（同段首次读到），随后 A 以新范围重入画布、无新可信样本：
		// Leave 之前的样本按时刻作废，B12 照常预设。
		bool W7p(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			if (!f.Enter() || !f.Hover(7, { 100, 100 })) return false;
			f.Step("A sample on the control, then A leaves, in one section");
			if (!f.Hover(7, { 200, 50 }, true, false)) return false;
			f.PointerMessage(WM_POINTERLEAVE, 1, 7, { 200, 50 }, 0);
			return f.RunSections(1) && f.Enter(2, 7, { 100, 100 }) && f.Wake();
		}
		// W7q（Codex r11）：B 绑定、A 沿用 Claimed；A 在控件上重入：可信样本先到，范围请求在本段读过范围代际之后才入队
		// （屏障停在 TakeLeave 标记）。B8 不解绑，A 的样本被绑定过滤留给补判；取到 A 的重入范围结束沿用，但晚于 Down 的样本不作废，
		// B12 补判命中控件、只登记绑定。
		bool W7q(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			if (!f.Enter() || !f.Hover(7, { 100, 100 })) return false;
			f.recorder.ArmRouteClaimed();
			if (!f.Down(7, { 200, 50 }) || !f.Up(7, { 200, 50 }) || !f.Enter(2, 9, { 100, 100 }) || !f.Hover(9, { 100, 100 })) return false;
			f.Step("A re-enters on the control: sample first, range after the revision read");
			if (!f.Hover(7, { 200, 50 }, true, false)) return false;
			f.recorder.ArmBarrier(TracePoint::PointerTakeLeave, 0);
			(void)f.input.PublishControlWake();
			if (!f.recorder.GrantUntilBarrier(10)) { f.recorder.ReleaseBarrier(); f.error = "take-leave barrier not reached"; return false; }
			f.PointerMessage(WM_POINTERENTER, 3, 7, { 200, 50 }, POINTER_MESSAGE_FLAG_NEW | POINTER_MESSAGE_FLAG_INRANGE);
			f.recorder.ReleaseBarrier();
			return f.RunSections(2) && f.Next();
		}
		// —— E3（design §10.6）：窗口级批量清理只撤销未激活凭据；Hard 撤销主动唤醒（W10）。——
		// W9a：已发布的已激活 Click 在取走前遭窗口级清理（RevokePending）→ 照常播放。
		bool W9a(Fixture& f)
		{
			f.Step("window-level cleanup before take");
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now, now);
			if (!f.PublishClick(click, false)) { f.error = "publish"; return false; }
			if (click->RevokePending()) { f.error = "activated click revoked by pending-only cleanup"; return false; }
			(void)f.input.PublishControlWake();
			return f.RunSections(1);
		}
		// W9b：未激活凭据遭窗口级清理 → 撤销，发布被拒（与 S21c 同结局）。
		bool W9b(Fixture& f)
		{
			f.Step("window-level cleanup of a pending click");
			const auto now = f.recorder.Now();
			auto click = f.MakeClick("c1", 201, now, 0);
			if (!click->RevokePending() || click->ActivateAt(now) || f.PublishClick(click)) { f.error = "pending click survived cleanup"; return false; }
			return f.RunSections(1);
		}
		// W10a：已播放的 Click 遭 Hard 撤销：不手动唤醒，凭据的撤销唤醒使绘制线程复核并解绑（#1）。
		bool W10a(Fixture& f)
		{
			f.clicks.SetWake([&f] { (void)f.input.PublishControlWake(); });
			if (!f.Click("c1", 201)) return false;
			// 先确认绘制线程停在空闲等待（收尾轮数由帧调度决定，不计段数），再撤销：唤醒只能来自撤销本身。
			f.Step("settle into the idle wait", false);
			bool waiting = false;
			for (unsigned round = 0; round < 6 && !waiting; ++round)
			{
				if (!f.recorder.WaitStopped(5000ms)) break;
				if (f.recorder.State() == ThreadState::Waiting && f.recorder.StillWaitingFor(50ms)) { waiting = true; break; }
				if (f.recorder.State() == ThreadState::Parked && !f.recorder.GrantOne()) break;
			}
			if (!waiting) { f.error = "draw thread did not enter the idle wait"; return false; }
			f.Step("hard revoke wakes the draw thread");
			// 保护期内的等待以 251 ms 期限为上限（手动时钟不走）；撤销在等待开始 ≥50 ms 后发生，200 ms 内醒来只能来自撤销唤醒。
			const auto waitStart = f.recorder.WaitStartedAt();
			f.keepAlive.back()->RevokeHard();
			if (!f.recorder.WaitParked(1000ms)) { f.error = "hard revocation did not wake the idle draw thread"; return false; }
			const auto woke = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - waitStart);
			if (woke > 200ms) { f.error = "draw thread woke only at the protection deadline (" + std::to_string(woke.count()) + " ms)"; return false; }
			return f.RunSections(1);
		}
		// —— 实机 12-11 修正 ——
		// W12a：门禁关闭期间进入范围（如白板切换中准入关闭），门禁恢复后笔仍悬停且没有新的 Pointer 消息（RTS 模式）：
		// 门禁恢复边沿用关闭时保留的候选重建范围并预设，落笔匹配范围。
		bool W12a(Fixture& f)
		{
			return f.Admission(true) && f.Enter() && f.Admission(false) && f.Down() && f.Up();
		}
		// W12c：笔按控件（Claimed）后停在控件上方，门禁关闭再恢复（如切换选择模式）：补登记的范围不是重入，路由沿用保持，
		// 不在控件上方预设；笔移回画布（晚于 Down 的可信样本）后恢复预设。
		bool W12c(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			if (!f.Enter() || !f.Hover(7, { 100, 100 })) return false;
			f.recorder.ArmRouteClaimed();
			return f.Down(7, { 200, 50 }) && f.Up(7, { 200, 50 }) && f.Selection(true) && f.Selection(false) && f.Hover(7, { 100, 100 });
		}
		// W12d（Codex r2）：门禁恢复与落笔之间没有触觉段：首笔 await_range，候选保留到接触结束后补登记，下一笔匹配范围。
		bool W12d(Fixture& f)
		{
			if (!f.Admission(true) || !f.Enter()) return false;
			f.Step("admission open + down");
			f.input.SetAdmissionBlocked(false);
			if (!f.input.PublishDown(1, 7, InputDeviceType::Pen, f.Snapshot(ContactPhase::Down, 7, { 100, 100 }, SpeedEraser::SourceRecognition::PointerCursor, false)))
			{
				f.error = "PublishDown rejected";
				return false;
			}
			return f.Run([](const RecordedEvent& event) { return event.event.point == TracePoint::Route && event.event.a == 7 && event.text == "stroke"; }, 2) &&
				f.Up() && f.Next() && f.Down(7, { 110, 110 }) && f.Up(7, { 110, 110 });
		}
		// W12e（Codex r2）：静止悬停在控件上（无路由沿用）时门禁关闭再恢复（选择模式开关）：补登记的范围在层确认前不预设，移到画布后恢复。
		bool W12e(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			// 层未确认期间换工具（B15）也不预设（Codex r3）。
			return f.Enter(1, 7, { 200, 50 }) && f.Hover(7, { 200, 50 }) && f.Selection(true) && f.Selection(false) &&
				f.Tool(DrawingTool::Highlighter) && f.Hover(7, { 100, 100 });
		}
		// W12f（Codex r4）：上一笔落在画布（Canvas 路由沿用），抬笔后门禁关闭再恢复且没有新的悬停样本：旧路由不算确认，暂缓；
		// 画布上的新可信样本到来后恢复。
		bool W12f(Fixture& f)
		{
			f.HoverSeam(kHoverControl);
			return f.Enter() && f.Hover(7, { 100, 100 }) && f.Down() && f.Up() && f.Selection(true) && f.Selection(false) &&
				f.Tool(DrawingTool::Highlighter) && f.Hover(7, { 110, 110 });
		}
		// W12g（Codex r4）：笔悬停中准入关闭（封口，如白板翻页）再恢复，无新 Enter：封口保留同窗候选，恢复后补登记，落笔匹配范围。
		bool W12g(Fixture& f)
		{
			return f.Enter() && f.Admission(true) && f.Admission(false) && f.Down() && f.Up();
		}
		// W12b：候选在 Leave 后作废：门禁恢复不重建，落笔等待新范围（RTS Down 不能单独复活旧身份）。
		bool W12b(Fixture& f)
		{
			return f.Admission(true) && f.Enter() &&
				f.PointerOnly("leave", WM_POINTERLEAVE, 1, 7, { 100, 100 }, 0) && f.Admission(false) && f.Down();
		}

		const Scenario kScenarios[] = {
			{ "S01", {}, S1 }, { "S02", {}, S2 }, { "S03", {}, S3 }, { "S04", {}, S4 }, { "S05", {}, S5 }, { "S06", {}, S6 },
			{ "C02", {}, C2 }, { "S07a", {}, S7a }, { "S07b", {}, S7b }, { "S07c", {}, S7c }, { "S07d", {}, S7d },
			{ "S08", {}, S8 }, { "S09", {}, S9 }, { "S10", {}, S10 }, { "S11", {}, S11 }, { "S12a", {}, S12a },
			{ "S12b", {}, S12b }, { "S12c", {}, S12c }, { "S13", {}, S13 }, { "S15", {}, S15 }, { "S17", {}, S17 },
			{ "S18a", {}, S18a }, { "S19", {}, S19 }, { "S20", {}, S20 }, { "S21a", {}, S21a }, { "S21b", {}, S21b },
			{ "S21c", {}, S21c }, { "S22a", {}, S22a },
			{ "S23", { .tool = DrawingTool::Highlighter }, S23 }, { "S24", { .tool = DrawingTool::Eraser }, S23 },
			{ "S25a", { .tool = DrawingTool::Highlighter }, S25a }, { "S25b", { .tool = DrawingTool::Highlighter }, S25b },
			{ "S26", {}, S26 }, { "S28", {}, S28 }, { "S29", {}, S29 }, { "S30", {}, S30 }, { "S31", {}, S31 }, { "S31b", {}, S31b },
			{ "S34a", {}, S34a }, { "S35b", {}, S35b }, { "S36", { .hapticFeedbackEnabled = false }, S36 },
			{ "S37", {}, S37 }, { "S40", {}, S40 }, { "C07", {}, C7 }, { "C08a", {}, C8a }, { "C08b", {}, C8b },
			{ "X6a", {}, X6a }, { "X6b", {}, X6b }, { "X7a", {}, X7a }, { "X7b", {}, X7b },
			{ "S14", {}, S14 }, { "X2", {}, X2 }, { "C09", {}, C9 }, { "S07e", {}, S7e }, { "S18b", {}, S18b },
			{ "S35a", {}, S35a }, { "S34c", {}, S34c }, { "C04", {}, C4 },
			{ "S31c", {}, S31c }, { "S30b", {}, S30b }, { "W1a", {}, W1a }, { "W1b", {}, W1b }, { "W5a", {}, W5a },
			{ "W5b", {}, W5b }, { "S19b", {}, S19b }, { "W6a", {}, W6a }, { "W6b", {}, W6b }, { "W6c", {}, W6c },
			{ "W6d", {}, W6d }, { "N3a", {}, N3a }, { "N3b", {}, N3b }, { "N3c", {}, N3c },
			{ "Z3a", {}, Z3a }, { "Z3b", {}, Z3b }, { "N4", {}, N4 }, { "S32", {}, S32 }, { "X9", {}, X9 },
			{ "W5c", {}, W5c }, { "Z3cBefore", {}, Z3cBefore }, { "Z3cAfter", {}, Z3cAfter }, { "N5", {}, N5 },
			{ "N2", {}, N2 }, { "X5", { .deviceProbe = true }, X5 }, { "S33", { .whiteboard = true }, S33 },
			{ "W1c", {}, W1c }, { "W1d", {}, W1d }, { "W1e", {}, W1e }, { "W6e", {}, W6e }, { "W4a", {}, W4a },
			{ "W7a", {}, W7a }, { "W7b", {}, W7b }, { "W7c", {}, W7c }, { "W7d", {}, W7d }, { "W7e", {}, W7e }, { "W7f", {}, W7f },
			{ "W7g", {}, W7g }, { "W7h", {}, W7h }, { "W8a", {}, W8a }, { "W7i", {}, W7i }, { "W7j", {}, W7j }, { "W7k", {}, W7k }, { "W7l", {}, W7l }, { "W7m", {}, W7m }, { "W7n", {}, W7n }, { "W7o", {}, W7o }, { "W7p", {}, W7p }, { "W7q", {}, W7q },
			{ "W9a", {}, W9a }, { "W9b", {}, W9b }, { "W10a", {}, W10a },
			{ "W12a", {}, W12a }, { "W12b", {}, W12b }, { "W12c", {}, W12c }, { "W12d", {}, W12d, true }, { "W12e", {}, W12e }, { "W12f", {}, W12f }, { "W12g", {}, W12g },
		};

		std::filesystem::path BaselineDirectory()
		{
			wchar_t buffer[1024]{};
			if (GetEnvironmentVariableW(L"INKEYS_HAPTIC_TRACE_DIR", buffer, 1024)) return buffer;
			GetModuleFileNameW(nullptr, buffer, 1024);
			// 从程序所在目录逐级向上找到仓库，程序放在 Build 的哪一层都可以。
			for (auto root = std::filesystem::path(buffer).parent_path(); root != root.parent_path(); root = root.parent_path())
				if (const auto data = root / L"Tests" / L"draw3" / L"data" / L"haptic-trace"; std::filesystem::exists(data)) return data;
			return {};
		}

		std::vector<std::string> ReadLines(const std::filesystem::path& path)
		{
			std::vector<std::string> lines;
			std::ifstream file(path, std::ios::binary);
			std::string line;
			while (std::getline(file, line))
			{
				if (!line.empty() && line.back() == '\r') line.pop_back();
				if (!line.empty() && line.front() != ';') lines.push_back(line);
			}
			return lines;
		}
		// 去掉没有任何触觉事件的空循环并重新编号。循环每轮只处理一条唤醒，后台线程（识别、保存等）何时唤醒绘制循环
		// 没有约定，空循环会偶尔多出一轮。每轮各一次的 b6 与空取计数随空循环一起扣除，漏掉仲裁仍会对不上。
		// looseLoops：同时去掉轮次编号，计数改为与轮数之差，漏掉仲裁同样会对不上。
		std::vector<std::string> WithoutEmptyLoops(const std::vector<std::string>& lines, bool looseLoops = false)
		{
			std::vector<std::string> result;
			std::size_t begin = 0;
			for (std::size_t end = 0; end < lines.size(); ++end)
			{
				unsigned sections = 0, b6 = 0, leave0 = 0, click0 = 0;
				if (std::sscanf(lines[end].c_str(), "  sections=%u b6=%u leave0=%u click0=%u", &sections, &b6, &leave0, &click0) != 4) continue;
				std::vector<unsigned> used;
				for (auto i = begin; i < end; ++i)
				{
					unsigned index = 0;
					const bool numbered = std::sscanf(lines[i].c_str(), "s%u ", &index) == 1;
					if (numbered && (used.empty() || used.back() != index)) used.push_back(index);
					result.push_back(numbered ? "s" + (looseLoops ? std::string() : std::to_string(used.size())) + lines[i].substr(lines[i].find(' ')) : lines[i]);
				}
				const int empty = looseLoops ? static_cast<int>(sections) : static_cast<int>(sections) - static_cast<int>(used.size());
				result.push_back("  events in " + (looseLoops ? std::string("any") : std::to_string(used.size())) + " loops, b6 " + std::to_string(static_cast<int>(b6) - empty)
					+ " leave0 " + std::to_string(static_cast<int>(leave0) - empty) + " click0 " + std::to_string(static_cast<int>(click0) - empty));
				begin = end + 1;
			}
			result.insert(result.end(), lines.begin() + begin, lines.end());
			return result;
		}
	}
}

int RunHapticTraceTest() noexcept
{
	using namespace HapticTrace;
	_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
	_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
	int failures = 0;
	try
	{
		wchar_t update[8]{};
		const bool record = GetEnvironmentVariableW(L"INKEYS_HAPTIC_TRACE_UPDATE", update, 8) > 0;
		wchar_t only[64]{};
		const bool filtered = GetEnvironmentVariableW(L"INKEYS_HAPTIC_TRACE_ONLY", only, 64) > 0;
		const auto directory = BaselineDirectory();
		if (record) std::filesystem::create_directories(directory);
		SetPointerDetailsProviderForTest(ProvidePointer, &Pointers());
		unsigned matched = 0;
		for (const auto& scenario : kScenarios)
		{
			if (filtered)
			{
				std::wstring id(scenario.id, scenario.id + std::strlen(scenario.id));
				if (id != only) continue;
			}
			++matched;
			std::vector<std::string> lines;
			std::string error;
			{
				Fixture fixture;
				if (fixture.Start(scenario.options) && !scenario.run(fixture) && fixture.error.empty())
					fixture.error = "scenario returned false without an error";
				fixture.Stop(); // Stop 自身也断言退出（B21 / 预期异常）
				error = fixture.error;
				lines = fixture.recorder.Lines();
			}
			{
				std::scoped_lock lock(Pointers().mutex);
				Pointers().entries.clear();
			}
			const auto path = directory / (std::string(scenario.id) + ".txt");
			if (!error.empty())
			{
				++failures;
				(void)Inkeys::Testing::Record(false, std::string("haptic trace ") + scenario.id + ": " + error);
				std::fprintf(stderr, "[HapticTrace] FAIL %s: %s\n", scenario.id, error.c_str());
				for (const auto& line : lines) std::fprintf(stderr, "    %s\n", line.c_str());
				continue;
			}
			if (record)
			{
				std::ofstream file(path, std::ios::binary | std::ios::trunc);
				file << "; " << scenario.id << " haptic trace baseline (E0, generated from current behavior)\n";
				for (const auto& line : lines) file << line << "\n";
				file.flush();
				if (!file)
				{
					++failures;
					std::fprintf(stderr, "[HapticTrace] FAIL %s: cannot write baseline\n", scenario.id);
					continue;
				}
				std::fprintf(stderr, "[HapticTrace] RECORD %s (%zu lines)\n", scenario.id, lines.size());
				for (const auto& line : lines) std::fprintf(stderr, "    %s\n", line.c_str());
				continue;
			}
			const auto expected = WithoutEmptyLoops(ReadLines(path), scenario.looseLoops);
			lines = WithoutEmptyLoops(lines, scenario.looseLoops);
			if (expected != lines)
			{
				++failures;
				std::fprintf(stderr, "[HapticTrace] FAIL %s: trace differs from %ls\n", scenario.id, path.c_str());
				const auto count = (std::max)(expected.size(), lines.size());
				bool firstDifference = true;
				for (std::size_t i = 0; i < count; ++i)
				{
					const auto& want = i < expected.size() ? expected[i] : std::string("<missing>");
					const auto& got = i < lines.size() ? lines[i] : std::string("<missing>");
					if (want != got && std::exchange(firstDifference, false))
						(void)Inkeys::Testing::Record(false, std::string("haptic trace ") + scenario.id + " line " + std::to_string(i + 1)
							+ ": expected [" + want + "] actual [" + got + "]");
					std::fprintf(stderr, "    %c %-60s | %s\n", want == got ? ' ' : '!', want.c_str(), got.c_str());
				}
			}
			else std::fprintf(stderr, "[HapticTrace] PASS %s\n", scenario.id);
		}
		SetPointerDetailsProviderForTest(nullptr, nullptr);
		if (matched == 0) { ++failures; Report("FAIL", "haptic trace: no scenario matched INKEYS_HAPTIC_TRACE_ONLY"); }
	}
	catch (...)
	{
		++failures;
		Report("FAIL", "haptic trace unexpected exception");
	}
	if (failures == 0) Report("PASS", "haptic trace scenarios");
	return failures == 0 ? 0 : 1;
}
