using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Threading;

namespace PptCOM
{
    internal struct SlideShowObservationStamp
    {
        public long Generation;
        public long Session;
        public long Binding;
        public string Lifecycle;
        public long Window;
        public long PageChangeSequence;
        public bool PageEventsTrusted;
    }

    // 事件只推进轻量代次；JSON 由既有 service owner 构造，getter 永不访问 Office。
    internal sealed class SlideShowSessionCache
    {
        private readonly object gate = new object();
        private long generation;
        private long session;
        private long binding;
        private bool knownActive;
        private bool beginPending;
        private string lifecycle = "Unknown";
        private long window;
        private long stateRevision;
        private long continuousSettledPressId;
        private long pageChangeSequence;
        private bool pageEventsTrusted;
        private readonly Action invalidateContinuousNavigation;
        private string fingerprint;
        private string serialized = string.Empty;
        // 上次实际发布的活动页由 owner 预先序列化成“同场忙碌”形状；换页事件只引用纯值，不在回调里序列化。
        private string pendingDescriptorJson;
        private long pendingSession;
        private long pendingBinding;

        public SlideShowSessionCache(Action invalidateContinuousNavigation = null)
        {
            this.invalidateContinuousNavigation = invalidateContinuousNavigation;
            Publish(Capture(), PresentationDescriptorValue.CreateStatus("Unavailable", 0), "Unknown");
        }

        public SlideShowObservationStamp Begin(long bindingRevision, bool ready = true)
        {
            lock (gate)
            {
                if (invalidateContinuousNavigation != null) invalidateContinuousNavigation();
                if (binding != bindingRevision) pageEventsTrusted = false;
                binding = bindingRevision;
                ++session;
                ++generation;
                knownActive = true;
                beginPending = !ready;
                lifecycle = ready ? "Active" : "Unknown";
                window = 0;
                return Capture();
            }
        }

        public void FinishBegin(SlideShowObservationStamp stamp)
        {
            lock (gate)
            {
                // 同场回调内可能又有页事件；按 session 校验，不把它误当新一场或永久留在 pending。
                if (!beginPending || !knownActive || stamp.Session != session || stamp.Binding != binding) return;
                beginPending = false;
                lifecycle = "Active";
                ++generation;
            }
        }

        public void Observe(long bindingRevision, bool? active, long hwnd)
        {
            lock (gate)
            {
                if (binding != bindingRevision)
                {
                    if (invalidateContinuousNavigation != null) invalidateContinuousNavigation();
                    pageEventsTrusted = false;
                    binding = bindingRevision;
                    knownActive = false;
                    beginPending = false;
                    window = 0;
                    ++generation;
                }
                string next = active.HasValue ? (active.Value ? "Active" : "Inactive") : "Unknown";
                if (active == true)
                {
                    if (!knownActive || (window != 0 && hwnd != 0 && window != hwnd))
                    {
                        if (invalidateContinuousNavigation != null) invalidateContinuousNavigation();
                        ++session;
                        ++generation;
                    }
                    knownActive = true;
                    if (hwnd != 0 && window != hwnd)
                    {
                        window = hwnd;
                        ++generation;
                    }
                }
                else if (active == false)
                {
                    if (knownActive && invalidateContinuousNavigation != null) invalidateContinuousNavigation();
                    knownActive = false;
                    beginPending = false;
                    window = 0;
                }
                if (lifecycle != next)
                {
                    lifecycle = next;
                    ++generation;
                }
            }
        }

        public void InvalidateBinding(long bindingRevision)
        {
            lock (gate)
            {
                // 已收到真正 End 后的清理不能用 Unknown 覆盖它，避免 native 采样错过退出边沿。
                Observe(bindingRevision, lifecycle == "Inactive" ? (bool?)false : null, 0);
            }
        }

        public bool ObserveIfCurrent(SlideShowObservationStamp stamp,
            long bindingRevision, bool? active, long hwnd)
        {
            lock (gate)
            {
                if (beginPending || stamp.Generation != generation || stamp.Binding != binding) return false;
                Observe(bindingRevision, active, hwnd);
                return true;
            }
        }

        public bool ObserveWindow(SlideShowObservationStamp stamp, long bindingRevision,
            bool active, bool replaced, long hwnd)
        {
            lock (gate)
            {
                if (stamp.Generation != generation || stamp.Binding != binding) return false;
                // Begin 的回调只提示；真正取得窗口后才完成。无事件也按 COM identity 推进场次。
                if (active && beginPending) FinishBegin(stamp);
                else if (active && replaced && knownActive) Begin(bindingRevision);
                Observe(bindingRevision, active, hwnd);
                return true;
            }
        }

        public void PageChanged()
        {
            lock (gate) { ++generation; }
        }

        // 换页事件：先让换页前开始的 owner 读取失效；本场已发布活动页时改发同场 TransientBusy，
        // native 按同场 busy 只暂停墨迹输入、保留画布与页码，直到 owner 发布新页。
        public void MarkPagePending(long? expectedBinding = null)
        {
            lock (gate)
            {
                if (expectedBinding.HasValue && expectedBinding.Value != binding) return;
                ++pageChangeSequence;
                pageEventsTrusted = true;
                ++generation;
                // 非 Active、本场尚无发布或绑定已变时不能借用旧描述符，只推进代次。
                if (!knownActive || lifecycle != "Active" || pendingDescriptorJson == null ||
                    pendingSession != session || pendingBinding != binding) return;
                CommitLocked(BuildContent(session, binding, lifecycle, "Unknown", pendingDescriptorJson));
            }
        }

        public SlideShowObservationStamp Capture()
        {
            lock (gate)
            {
                return new SlideShowObservationStamp
                {
                    Generation = generation, Session = session, Binding = binding,
                    Lifecycle = lifecycle, Window = window,
                    PageChangeSequence = pageChangeSequence, PageEventsTrusted = pageEventsTrusted
                };
            }
        }

        public bool Matches(long expectedSession)
        {
            lock (gate)
            {
                return expectedSession > 0 && session == expectedSession &&
                    knownActive && lifecycle == "Active";
            }
        }

        // 与绑定/场次失效串行。回调只操作准入纯值，且不能在这里等待。
        public bool WithActiveBinding(long expectedSession, long expectedBinding, Func<bool> action)
        {
            lock (gate)
                return binding == expectedBinding && Matches(expectedSession) && action();
        }

        public bool IsCurrent(SlideShowObservationStamp stamp)
        {
            lock (gate) { return stamp.Generation == generation && stamp.Binding == binding; }
        }

        public bool Publish(SlideShowObservationStamp stamp,
            PresentationDescriptorValue descriptor, string pageStatus, long settledPressId = 0)
        {
            if (descriptor == null || descriptor.bindingRevision != stamp.Binding) return false;
            if (stamp.Lifecycle != "Active")
            {
                descriptor = PresentationDescriptorValue.CreateStatus("Unavailable", stamp.Binding);
                pageStatus = "Unknown";
            }
            string descriptorJson = PresentationDescriptorJson.Serialize(descriptor);
            string pendingJson = stamp.Lifecycle == "Active" ? SerializePendingDescriptor(descriptor) : null;
            lock (gate)
            {
                // COM 读取期间发生 Begin/End/换页时，旧结果不能复活旧场次或旧页。
                if (stamp.Generation != generation || stamp.Binding != binding) return false;
                if (stamp.Lifecycle == "Active" && pageStatus != "Unknown" && descriptor.slideShowHwnd != 0)
                {
                    // WPS 的 HWND 也用相同 late-bound descriptor，避免依赖 PIA cast 才能识别换窗。
                    if (window != 0 && window != descriptor.slideShowHwnd)
                    {
                        if (invalidateContinuousNavigation != null) invalidateContinuousNavigation();
                        settledPressId = 0;
                        ++session;
                        ++generation;
                        stamp.Session = session;
                    }
                    window = descriptor.slideShowHwnd;
                }
                if (lifecycle == "Active")
                    continuousSettledPressId = Math.Max(continuousSettledPressId, settledPressId);
                pendingDescriptorJson = pendingJson;
                pendingSession = stamp.Session;
                pendingBinding = stamp.Binding;
                CommitLocked(BuildContent(stamp.Session, stamp.Binding, stamp.Lifecycle, pageStatus, descriptorJson));
                return true;
            }
        }

        public bool PublishContinuousPage(SlideShowObservationStamp stamp,
            PresentationDescriptorValue descriptor, string pageStatus, Action publishPage, Func<bool> admit = null)
        {
            string descriptorJson = PresentationDescriptorJson.Serialize(descriptor);
            string pendingJson = SerializePendingDescriptor(descriptor);
            lock (gate)
            {
                // 用户裁定：偏旧的页码不丢弃（随后的读页或松手后的完整观察会纠正），只在换场时放弃。
                if (stamp.Session != session || stamp.Binding != binding || lifecycle != "Active" ||
                    (admit != null && !admit())) return false;
                publishPage();
                pendingDescriptorJson = pendingJson;
                pendingSession = session;
                pendingBinding = binding;
                CommitLocked(BuildContent(session, binding, lifecycle, pageStatus, descriptorJson));
                return true;
            }
        }

        // 与 PresentationDescriptorReader 的既有 busy 形状一致：保留页码、HWND、进程与文稿身份，去掉 SlideID。
        private static string SerializePendingDescriptor(PresentationDescriptorValue descriptor)
        {
            try
            {
                PresentationDescriptorValue pending = descriptor.Clone();
                pending.status = "TransientBusy";
                pending.currentSlideId = null;
                pending.slideIds = new int[0];
                return PresentationDescriptorJson.Serialize(pending);
            }
            catch
            {
                // 备用形状失败只放弃换页待定发布，不能改变本次正常发布结果。
                return null;
            }
        }

        private string BuildContent(long showSession, long bindingRevision,
            string showLifecycle, string pageStatus, string descriptorJson)
        {
            return "\"showSessionRevision\":" + showSession.ToString(CultureInfo.InvariantCulture) +
                ",\"bindingRevision\":" + bindingRevision.ToString(CultureInfo.InvariantCulture) +
                ",\"continuousSettledPressId\":" + continuousSettledPressId.ToString(CultureInfo.InvariantCulture) +
                ",\"lifecycle\":\"" + showLifecycle + "\",\"pageStatus\":\"" + pageStatus +
                "\",\"descriptor\":" + descriptorJson + "}";
        }

        // 调用方须持有 gate；内容未变时不推进 stateRevision。
        private void CommitLocked(string content)
        {
            if (fingerprint == content) return;
            ++stateRevision;
            serialized = "{\"schemaVersion\":1,\"stateRevision\":" +
                stateRevision.ToString(CultureInfo.InvariantCulture) + "," + content;
            fingerprint = content;
        }

        public string GetSince(long afterRevision)
        {
            lock (gate) { return afterRevision == stateRevision ? string.Empty : serialized; }
        }
    }

    internal enum SlideShowOwnerOperation { ExitShow, ExitAnnotation, Next, Previous, View, Activate }

    internal sealed class SlideShowExitRequest
    {
        private readonly object gate = new object();
        private bool cancelled;
        private bool executing;
        private bool completed;
        private int result;
        public readonly long Session;
        public readonly SlideShowOwnerOperation Operation;
        public readonly SlideShowObservationStamp Stamp;
        public readonly bool HasStamp;
        public readonly bool Check;
        public long DiagnosticId;

        public SlideShowExitRequest(long session, SlideShowOwnerOperation operation = SlideShowOwnerOperation.ExitShow)
        {
            Session = session;
            Operation = operation;
        }

        public SlideShowExitRequest(SlideShowObservationStamp stamp,
            SlideShowOwnerOperation operation, bool check)
            : this(stamp.Session, operation)
        {
            Stamp = stamp;
            HasStamp = true;
            Check = check;
        }

        public bool IsCancelled { get { lock (gate) { return cancelled; } } }
        public bool IsCompleted { get { lock (gate) { return completed; } } }
        public bool HasStarted { get { lock (gate) { return executing; } } }

        public bool TryBeginExecution()
        {
            lock (gate)
            {
                if (cancelled || completed) return false;
                executing = true;
                return true;
            }
        }

        public int Wait(int milliseconds)
        {
            Stopwatch timer = Stopwatch.StartNew();
            lock (gate)
            {
                while (!completed)
                {
                    int remaining = milliseconds - (int)Math.Min(int.MaxValue, timer.ElapsedMilliseconds);
                    if (remaining <= 0)
                    {
                        // 仅取消尚未进入 Office 的操作；已经执行中的 COM 调用无法撤销或重试。
                        if (!executing) cancelled = true;
                        return -1;
                    }
                    Monitor.Wait(gate, remaining);
                }
                return result;
            }
        }

        public void Complete(int value)
        {
            lock (gate)
            {
                result = value;
                completed = true;
                Monitor.PulseAll(gate);
            }
        }
    }

    // 复用唯一 owner：事件唤醒不会提前运行 ROT；超时请求留在队列中也不能稍后执行。
    internal sealed class SlideShowOwnerMailbox
    {
        private readonly AutoResetEvent wake = new AutoResetEvent(false);
        private readonly object gate = new object();
        private readonly Queue<SlideShowExitRequest> exits = new Queue<SlideShowExitRequest>();
        private long nextMaintenance;
        private bool running;
        private int ownerThreadId;

        public bool IsOwner { get { return Thread.CurrentThread.ManagedThreadId == ownerThreadId; } }

        public void Start()
        {
            lock (gate)
            {
                running = true;
                ownerThreadId = Thread.CurrentThread.ManagedThreadId;
                nextMaintenance = 0;
            }
        }

        public void Stop()
        {
            List<KeyValuePair<SlideShowExitRequest, long>> drained = null;
            if (PptPerfTrace.Enabled)
                try { drained = new List<KeyValuePair<SlideShowExitRequest, long>>(); } catch { }
            lock (gate)
            {
                running = false;
                ownerThreadId = 0;
                while (exits.Count != 0)
                {
                    SlideShowExitRequest request = exits.Dequeue();
                    long qpc = PptPerfTrace.Timestamp();
                    request.Complete(-1);
                    if (drained != null)
                        try { drained.Add(new KeyValuePair<SlideShowExitRequest, long>(request, qpc)); } catch { }
                }
            }
            wake.Set();
            if (drained != null)
                foreach (var entry in drained) PptPerfTrace.Instant("mailbox-stop-drain", entry.Key, entry.Value, -1);
        }

        public void Wake() { wake.Set(); }

        public void MaintenanceCompleted()
        {
            nextMaintenance = Stopwatch.GetTimestamp() + Stopwatch.Frequency / 2;
        }

        public int MaintenanceWaitMilliseconds
        {
            get
            {
                long remaining = nextMaintenance - Stopwatch.GetTimestamp();
                return remaining <= 0 ? 0 : (int)Math.Min(500,
                    Math.Ceiling(remaining * 1000.0 / Stopwatch.Frequency));
            }
        }

        public bool Wait(int milliseconds) { return wake.WaitOne(milliseconds); }

        public int RequestExit(long session, int milliseconds)
        {
            return Request(session, SlideShowOwnerOperation.ExitShow, milliseconds);
        }

        public int RequestAnnotationExit(long session, int milliseconds)
        {
            return Request(session, SlideShowOwnerOperation.ExitAnnotation, milliseconds);
        }

        private int Request(long session, SlideShowOwnerOperation operation, int milliseconds)
        {
            SlideShowExitRequest request = new SlideShowExitRequest(session, operation);
            return Request(request, milliseconds);
        }

        public int Request(SlideShowExitRequest request, int milliseconds)
        {
            return Enqueue(request) ? request.Wait(milliseconds) : -1;
        }

        public bool Enqueue(SlideShowExitRequest request)
        {
            long queuedAt;
            lock (gate)
            {
                if (!running || exits.Count >= 8) return false;
                exits.Enqueue(request);
                queuedAt = PptPerfTrace.Timestamp();
            }
            wake.Set();
            PptPerfTrace.Instant("mailbox-enqueue", request, queuedAt);
            return true;
        }

        public void ProcessExits(Func<SlideShowExitRequest, int> execute,
            Func<bool> tryEnterCommand = null, Action exitCommand = null)
        {
            int remaining;
            lock (gate) remaining = exits.Count;
            // 每轮最多处理进入时的有界邮箱；持续新命令不能饿死页面维护。
            for (int index = 0; index < remaining; ++index)
            {
                SlideShowExitRequest request;
                lock (gate)
                {
                    if (exits.Count == 0) return;
                    request = exits.Peek();
                }
                // 排空等待在邮箱锁外完成。超时保留队首和原来的取消期限。
                bool enteredCommand = !request.IsCancelled && tryEnterCommand != null;
                if (enteredCommand && !tryEnterCommand()) return;
                try
                {
                    if (!DequeueAndExecute(request, execute)) return;
                }
                finally
                {
                    if (enteredCommand) exitCommand();
                }
            }
        }

        private bool DequeueAndExecute(SlideShowExitRequest request, Func<SlideShowExitRequest, int> execute)
        {
            long dequeuedAt;
            lock (gate)
            {
                if (exits.Count == 0 || exits.Peek() != request) return false;
                exits.Dequeue();
                dequeuedAt = PptPerfTrace.Timestamp();
            }
            PptPerfTrace.Instant("mailbox-dequeue", request, dequeuedAt);
            int result = -1;
            try
            {
                if (request.TryBeginExecution()) result = execute(request);
                else PptPerfTrace.Instant("mailbox-skipped", request, PptPerfTrace.Timestamp(), -1);
            }
            catch { result = -1; }
            finally
            {
                request.Complete(result);
                PptPerfTrace.Instant("mailbox-complete", request, PptPerfTrace.Timestamp(), result);
            }
            return true;
        }
    }

    internal static class SlideShowSessionExit
    {
        public static int Execute(SlideShowExitRequest request, SlideShowSessionCache state,
            object window, ILateBoundComAccessor accessor, Func<object, long> windowResolver = null)
        {
            if (request.IsCancelled || !state.Matches(request.Session) || window == null ||
                (request.HasStamp && !state.IsCurrent(request.Stamp))) return 0;
            SlideShowObservationStamp stamp = state.Capture();
            object view = null;
            object hwnd = null;
            try
            {
                if (stamp.Window != 0)
                {
                    if (windowResolver == null) hwnd = accessor.GetProperty(window, "HWND");
                    if (accessor.IsComObject(hwnd)) return -1;
                    long actualWindow = windowResolver != null ? windowResolver(window) :
                        (hwnd is IntPtr ? ((IntPtr)hwnd).ToInt64() : Convert.ToInt64(hwnd, CultureInfo.InvariantCulture));
                    // 句柄能力暂不可得不阻断对捕获 COM show 的控制；有新非零锚且不一致则拒绝。
                    if (actualWindow != 0 && actualWindow != stamp.Window) return 0;
                }
                view = accessor.GetProperty(window, "View");
                // 获取 View 可能泵送 Begin/End；调用前再校验，且绝不重新读取新场次窗口。
                if (request.IsCancelled || !state.IsCurrent(stamp) || !state.Matches(request.Session)) return 0;
                accessor.InvokeMethod(view, "Exit");
                return 1;
            }
            catch { return -1; }
            finally
            {
                accessor.Release(view);
                if (accessor.IsComObject(hwnd)) accessor.Release(hwnd);
            }
        }
    }

}
