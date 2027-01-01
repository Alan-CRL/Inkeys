/*
 * @file		PptCOM.cs
 * @brief		智绘教项目 PPT 联动插件
 * @note		PPT 联动插件 相关模块
 *
 * @envir		.NET Framework 4.0
 * @site		https://github.com/Alan-CRL/Inkeys
 *
 * @author		Alan-CRL
 * @qq			2685549821
 * @email		alan-crl@foxmail.com
*/

// 首次编译需要确认 .NET Framework 版本为 4.0，如果不一致请执行 <切换 .NET Framework 指南>
/////////////////////////////////////////////////////////////////////////////
// 切换 .NET Framework 指南
// .NET 版本默认为 .NET Framework 4.0 ，最低要求 .NET Framework 4.0
//
// 修改属性页中的指定框架
//
// 确认 PptCOM.manifest 中的 runtimeVersion 是你设置的版本全称（C:\Windows\Microsoft.NET\Framework），如 4.0.30319
// 生成 -> 清理 PptCOM，然后点击重新生成解决方案
//
// 其余疑问请咨询作者 QQ2685549821
/////////////////////////////////////////////////////////////////////////////

using Microsoft.Office.Core;
using Microsoft.Office.Interop.PowerPoint;
using System;
using System.CodeDom;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace PptCOM
{
    internal sealed class SlideShowWindowEvidence
    {
        public IntPtr Handle;
        public uint ProcessId;
        public string ClassName;
        public string Title;

        public static IntPtr Select(IEnumerable<SlideShowWindowEvidence> candidates,
            uint processId, string fileName)
        {
            if (processId == 0 || string.IsNullOrEmpty(fileName)) return IntPtr.Zero;
            SlideShowWindowEvidence selected = null;
            foreach (var candidate in candidates)
            {
                if (candidate.Handle == IntPtr.Zero || candidate.ProcessId != processId ||
                    !string.Equals(candidate.ClassName, "screenClass", StringComparison.OrdinalIgnoreCase)) continue;
                if (selected != null) return IntPtr.Zero;
                selected = candidate;
            }
            return selected != null && selected.Title != null &&
                selected.Title.IndexOf(fileName, StringComparison.OrdinalIgnoreCase) >= 0
                ? selected.Handle : IntPtr.Zero;
        }
    }

    [ComVisible(true)]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    [Guid("65F6E9C1-63EC-4003-B89F-8F425A3C2FEA")]
    public interface IPptCOMServer
    {
        // 初始化函数
        unsafe bool Initialization(int* TotalPage, int* CurrentPage, int* OffSignal);
        string CheckCOM();

        // 获取函数
        unsafe int PptComService();

        // 信息获取函数
        string SlideNameIndex();
        IntPtr GetPptHwnd();
        int GetSlideShowAnnotationTool();
        bool ExitSlideShowAnnotationTool();

        // 操控函数
        void NextSlideShow(bool check);
        void PreviousSlideShow();
        void EndSlideShow();
        void ViewSlideShow();
        void ActivateSildeShowWindow();

        // 追加在接口末尾，保持既有 COM 方法顺序不变。
        void SetConsoleOutputEnabled(bool enabled);
        string GetPresentationDescriptor();
    }

    // 独立查询扩展，不能向旧 IUnknown vtable 插入方法。
    [ComVisible(true)]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    [Guid("D7A63F98-43B8-4BA1-A875-B55A5A04DC3E")]
    public interface IPptCOMSessionState
    {
        string GetSlideShowState(long afterRevision);
        int EndSlideShowIfSession(long expectedShowSessionRevision);
    }

    // 独立查询扩展：PptCOM 日志经原生回调写入 Inkeys 统一日志；不改动 IPptCOMServer / IPptCOMSessionState 的 vtable。
    // 回调地址用 64 位整数传递：TlbExp 将 IntPtr 导出为 32 位 long，会截断 64 位进程的函数地址。
    [ComVisible(true)]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    [Guid("3B50033A-18B9-4A77-9FF0-962E4AD63521")]
    public interface IPptCOMLogging
    {
        // 0 = 撤销注册
        void SetLogCallback(long callback);
    }

    // 独立扩展，通过 QueryInterface 取得。
    [ComVisible(true)]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    [Guid("FD496327-D7D8-48D4-89A9-75F020BAA518")]
    public interface IPptCOMNavigation
    {
        int BeginContinuousNavigation(long showSessionRevision, long bindingRevision, long pressId);
        int NavigateContinuous(long showSessionRevision, long bindingRevision, long pressId, bool next, bool readPage);
        void EndContinuousNavigation(long pressId);
    }

    // 单击携带原始场次，独立 IID 保持已有接口的 vtable 不变。
    [ComVisible(true)]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    [Guid("1395C58E-82E0-4F4F-9906-C47D0E71EB1A")]
    public interface IPptCOMSessionNavigation
    {
        int NavigateIfSession(long showSessionRevision, long bindingRevision, bool next);
    }

    [ComVisible(true)]
    [ClassInterface(ClassInterfaceType.None)]
    [Guid("C44270BE-9A52-400F-AD7C-ED42050A77D8")]
    public class PptCOMServer : IPptCOMServer, IPptCOMSessionState, IPptCOMLogging, IPptCOMNavigation, IPptCOMSessionNavigation
    {
        private dynamic pptApplication;
        private dynamic pptActivePresentation;
        private dynamic pptSlideShowWindow;

        private readonly object presentationDescriptorLock = new object();
        private readonly PresentationDescriptorReader presentationDescriptorReader;
        private readonly ILateBoundComAccessor presentationAccessor;
        internal delegate int AcquireRot(out IRunningObjectTable table);
        private readonly AcquireRot runningObjectTableProvider;
        private readonly Action<object> rotTemporaryReleaser;
        // 翻页直连在调用线程借用 pptSlideShowWindow；owner 替换或释放该 root 时必须持同一把锁。
        private readonly object rootGate = new object();
        private readonly SlideShowSessionCache slideShowSession;
        // 叶子锁：rootGate → 会话 gate → 准入。准入内不调 Office，也不反向取锁。
        private readonly object viewAdmissionGate = new object();
        private enum ViewAdmission { Idle, Active, Draining }
        private const int AdmissionWaitMilliseconds = 100;
        private ViewAdmission viewAdmission;
        private int ownerViewInFlight, navigationInFlight;
        private bool ownerCommandInProgress, continuousStopping;
        private long continuousPressId, continuousSession, continuousBinding, lastContinuousPressId;
        private long continuousActivity, continuousCatchUpPressId;
        // 上次决定读页时的换页序号（准入锁保护）：2013 在 Next 返回后才到，读页以“上次读页以来收到过 2013”为准。
        private long continuousReadSequence;
        private int continuousAnnotationRefreshPending;
        // 只由 owner 使用，描述符发布时复核这次完整观察的代次。
        private long continuousObservedPressId;
        private SlideShowObservationStamp continuousObservedStamp;
        private ContinuousPage continuousPage;

        private sealed class ContinuousPage
        {
            public SlideShowObservationStamp Stamp;
            public long PressId;
            public int Index;
            public int? SlideId;
        }
        private readonly SlideShowOwnerMailbox slideShowOwner = new SlideShowOwnerMailbox();
        private readonly object annotationToolLock = new object();
        private long annotationToolSession, annotationToolBinding, annotationToolWindow;
        private int annotationToolCache;
        private PresentationDescriptorValue presentationDescriptorCache =
            PresentationDescriptorValue.CreateStatus("Unavailable", 0);
        // 仅 owner 持有的最后一次完整 StableSlideIds；公开 getter 仍只读 presentationDescriptorCache。
        private PresentationDescriptorValue stablePresentationTopology;
        private long stablePresentationTopologySession;
        private long presentationBindingRevision;
        private int presentationDescriptorRefreshPending = 1;
        private DateTime nextPresentationDescriptorRefreshUtc = DateTime.MinValue;
        private DateTime presentationDescriptorRetryUtc = DateTime.MaxValue;
        private int showObservationPending = 1;
        private string slideNameCache = string.Empty;
        private long slideShowHwndCache;
        // 仅 owner 使用。本轮控制页与兼容 raw 槽分开，旧数字不能替代本次观察。
        private SlideShowObservationStamp observedShow;
        private int observedPage;
        private int observedTotal;
        private long observedHwnd;
        private ComEventConnection eventConnection;

        private unsafe int* pptTotalPage;
        private unsafe int* pptCurrentPage;
        private unsafe int* offSignal;

        private bool forcePolling = false; // 强制轮询标志
        private bool bindingEvents; // 是否已绑定事件


        private const int SlideShowAnnotationToolNone = 0;
        private const int SlideShowAnnotationToolPen = 1;
        private const int SlideShowAnnotationToolLaser = 2;
        private const int SlideShowAnnotationToolHighlighter = 3;

        private const int SlideShowPointerNone = 0;
        private const int SlideShowPointerArrow = 1;
        private const int SlideShowPointerPen = 2;
        private const int SlideShowPointerAlwaysHidden = 3;
        private const int SlideShowPointerAutoArrow = 4;

        public PptCOMServer() : this(new MarshalLateBoundComAccessor()) { }

        internal PptCOMServer(ILateBoundComAccessor accessor)
        {
            slideShowSession = new SlideShowSessionCache(() => InvalidateContinuousNavigation(false));
            presentationAccessor = accessor;
            presentationDescriptorReader = new PresentationDescriptorReader(
                presentationAccessor, ResolveWindowProcessId, ResolveSlideShowHwnd);
        }

        // 测试只注入系统 ROT 边界；生产成员分派仍由原 dynamic accessor 完成。
        internal PptCOMServer(ILateBoundComAccessor accessor, AcquireRot acquireRot, Action<object> releaseRot)
            : this(accessor)
        {
            runningObjectTableProvider = acquireRot;
            rotTemporaryReleaser = releaseRot;
        }

        private static readonly bool pptOwnerDiagnosticsEnabled =
            string.Equals(Environment.GetEnvironmentVariable("INKEYS_PPTCOM_TRACE"), "1",
                StringComparison.Ordinal);
        private static long pptOwnerDiagnosticSequence;

        private static void TracePptOwnerDiagnostic(string message)
        {
            if (!pptOwnerDiagnosticsEnabled) return;
            ManagedLog.Channel(ManagedLog.LevelDebug, "[PptOwner] " + message);
        }

        private static double DiagnosticMilliseconds(long started)
        {
            return (Stopwatch.GetTimestamp() - started) * 1000.0 / Stopwatch.Frequency;
        }

        private static Type[] LegacyEventTypeMetadata()
        {
            // 仅保留旧 TLB 已导出的委托类型；不实例化、不订阅，生产事件走 raw 连接点。
            return new[] {
                typeof(EApplication_SlideShowNextSlideEventHandler),
                typeof(EApplication_SlideShowBeginEventHandler),
                typeof(EApplication_SlideShowEndEventHandler),
                typeof(EApplication_PresentationBeforeCloseEventHandler)
            };
        }

        // 初始化函数
        public unsafe bool Initialization(int* TotalPage, int* CurrentPage, int* OffSignal)
        {
            try
            {
                pptTotalPage = TotalPage;
                pptCurrentPage = CurrentPage;
                offSignal = OffSignal;

                return true;
            }
            catch
            {
            }

            return false;
        }
        public string CheckCOM()
        {
            string ret = "20261209a";
            return ret;
        }

        public void SetConsoleOutputEnabled(bool enabled)
        {
            // 仅设置 PptCOM 调试通道开关；输出经 IPptCOMLogging 注册的原生回调写入统一日志，不再重定向 Console。
            PptComDiagnostics.SetEnabled(enabled);
        }

        public void SetLogCallback(long callback)
        {
            ManagedLog.SetCallback(callback);
            if (callback == 0 || !PptComDiagnostics.Enabled) return;
            // 原生侧在 SetConsoleOutputEnabled 之后才注册回调；“已启用”事件在回调可用时补发。
            try
            {
                var module = typeof(PptCOMServer).Module;
                PptComDiagnostics.Event("enabled", "module=" + module.ModuleVersionId);
            }
            catch { }
        }

        public string GetPresentationDescriptor()
        {
            try
            {
                PresentationDescriptorValue snapshot;
                lock (presentationDescriptorLock)
                {
                    snapshot = presentationDescriptorCache.Clone();
                }
                // COM getter 只复制纯托管缓存；序列化期间不持锁，也不访问 Office。
                return PresentationDescriptorJson.Serialize(snapshot);
            }
            catch
            {
                return PresentationDescriptorJson.SerializeUnavailable(
                    Interlocked.Read(ref presentationBindingRevision));
            }
        }

        public string GetSlideShowState(long afterRevision)
        {
            return slideShowSession.GetSince(afterRevision);
        }

        public int EndSlideShowIfSession(long expectedShowSessionRevision)
        {
            SlideShowObservationStamp stamp = slideShowSession.Capture();
            if (stamp.Session != expectedShowSessionRevision ||
                !slideShowSession.Matches(expectedShowSessionRevision)) return 0;
            // 模态业务线程等待 owner 的实际执行结果；超时后排队请求失效。
            return RequestOwnerCommand(stamp, SlideShowOwnerOperation.ExitShow, false);
        }

        private void ProcessSlideShowExitRequests()
        {
            slideShowOwner.ProcessExits(ExecuteOwnerCommand, TryEnterOwnerCommand, ExitOwnerCommand);
        }

        private unsafe bool ContinuousOffSignal()
        {
            return continuousStopping || (offSignal != null && Thread.VolatileRead(ref *offSignal) != 0);
        }

        private bool TryEnterOwnerView(out long catchUpPressId)
        {
            lock (viewAdmissionGate)
            {
                catchUpPressId = 0;
                if (viewAdmission != ViewAdmission.Idle) return false;
                ++ownerViewInFlight;
                catchUpPressId = continuousCatchUpPressId;
                return true;
            }
        }

        private void ExitOwnerView()
        {
            lock (viewAdmissionGate)
            {
                --ownerViewInFlight;
                Monitor.PulseAll(viewAdmissionGate);
            }
        }

        private bool IsActivePressLocked(long session, long binding, long pressId)
        {
            return viewAdmission == ViewAdmission.Active && continuousPressId == pressId &&
                continuousSession == session && continuousBinding == binding && !ContinuousOffSignal();
        }

        public int BeginContinuousNavigation(long showSessionRevision, long bindingRevision, long pressId)
        {
            PptPerfSpan perf = PptPerfTrace.Begin("continuous-begin", slideShowSession.Capture());
            int result = 0;
            try
            {
                Stopwatch timer = Stopwatch.StartNew();
                long startSequence = slideShowSession.Capture().PageChangeSequence;
                if (!slideShowSession.WithActiveBinding(showSessionRevision, bindingRevision, () =>
                {
                    lock (viewAdmissionGate)
                    {
                        if (pressId <= 0 || ContinuousOffSignal() || ownerCommandInProgress ||
                            viewAdmission == ViewAdmission.Draining) return false;
                        if (!IsActivePressLocked(showSessionRevision, bindingRevision, pressId))
                        {
                            if (pressId <= lastContinuousPressId) return false;
                            // 新按压补偿旧按压丢失的 End；有在途调用时，本拍仍须跳过。
                            if (viewAdmission == ViewAdmission.Active) DrainContinuousLocked(false);
                            if (viewAdmission != ViewAdmission.Idle) return false;
                            viewAdmission = ViewAdmission.Active;
                            continuousPressId = lastContinuousPressId = pressId;
                            continuousSession = showSessionRevision;
                            continuousBinding = bindingRevision;
                            continuousReadSequence = startSequence;
                        }
                        continuousActivity = Stopwatch.GetTimestamp();
                        return true;
                    }
                })) return result;

                // Wait 只持准入锁，短间隔复核没有独立唤醒信号的 offSignal。
                bool timedOut = false;
                lock (viewAdmissionGate)
                {
                    while (IsActivePressLocked(showSessionRevision, bindingRevision, pressId) &&
                        ownerViewInFlight != 0)
                    {
                        int remaining = AdmissionWaitMilliseconds - (int)timer.ElapsedMilliseconds;
                        if (remaining <= 0)
                        {
                            timedOut = true;
                            break;
                        }
                        Monitor.Wait(viewAdmissionGate, Math.Min(remaining, 10));
                    }
                }
                // 会话 → 准入，复核迟到唤醒与场次、绑定变化。
                slideShowSession.WithActiveBinding(showSessionRevision, bindingRevision, () =>
                {
                    lock (viewAdmissionGate)
                    {
                        if (!IsActivePressLocked(showSessionRevision, bindingRevision, pressId)) return false;
                        result = timedOut || ownerViewInFlight != 0 ? -2 : 1;
                        return true;
                    }
                });
                return result;
            }
            finally
            {
                // begin/end 的 QPC 差记录准入屏障用时。
                perf.SetResult(result);
                perf.Dispose();
            }
        }

        public void EndContinuousNavigation(long pressId)
        {
            PptPerfSpan perf = PptPerfTrace.Begin("continuous-end", slideShowSession.Capture());
            int result = 0;
            try
            {
                lock (viewAdmissionGate)
                {
                    if (viewAdmission != ViewAdmission.Active || continuousPressId != pressId) return;
                    DrainContinuousLocked(false);
                    result = 1;
                }
            }
            finally { perf.SetResult(result); perf.Dispose(); }
        }

        private void DrainContinuousLocked(bool invalidate)
        {
            if (invalidate) continuousPage = null;
            if (viewAdmission == ViewAdmission.Active)
                viewAdmission = ViewAdmission.Draining;
            FinishContinuousDrainLocked();
            Monitor.PulseAll(viewAdmissionGate);
        }

        private void FinishContinuousDrainLocked()
        {
            if (viewAdmission != ViewAdmission.Draining || navigationInFlight != 0) return;
            // 清理也保留待确认的按压，只有新鲜的完整观察才能发布确认。
            continuousCatchUpPressId = continuousPressId;
            viewAdmission = ViewAdmission.Idle;
            continuousPressId = 0;
            continuousPage = null;
            Interlocked.Exchange(ref showObservationPending, 1);
            Interlocked.Exchange(ref presentationDescriptorRefreshPending, 1);
            Interlocked.Exchange(ref continuousAnnotationRefreshPending, 1);
            slideShowOwner.Wake();
        }

        private void InvalidateContinuousNavigation(bool stopping)
        {
            lock (viewAdmissionGate)
            {
                if (stopping) continuousStopping = true;
                DrainContinuousLocked(true);
            }
        }

        private void ExpireContinuousNavigation()
        {
            lock (viewAdmissionGate)
            {
                if (viewAdmission == ViewAdmission.Active && navigationInFlight == 0 &&
                    Stopwatch.GetTimestamp() - continuousActivity >= Stopwatch.Frequency)
                    DrainContinuousLocked(false);
            }
        }

        private int OwnerWaitMilliseconds(int wait)
        {
            lock (viewAdmissionGate)
            {
                if (viewAdmission == ViewAdmission.Active)
                {
                    long remaining = Stopwatch.Frequency - (Stopwatch.GetTimestamp() - continuousActivity);
                    if (remaining <= 0 && navigationInFlight != 0) return wait;
                    return Math.Min(wait, Math.Max(1,
                        (int)Math.Ceiling(remaining * 1000.0 / Stopwatch.Frequency)));
                }
                if (viewAdmission == ViewAdmission.Idle && presentationDescriptorRetryUtc != DateTime.MaxValue)
                    return Math.Min(wait, Math.Max(1,
                        (int)(presentationDescriptorRetryUtc - DateTime.UtcNow).TotalMilliseconds));
                return wait;
            }
        }

        private bool TryEnterOwnerCommand()
        {
            Stopwatch timer = Stopwatch.StartNew();
            lock (viewAdmissionGate)
            {
                if (ContinuousOffSignal() || ownerCommandInProgress) return false;
                DrainContinuousLocked(false);
                while (viewAdmission == ViewAdmission.Draining && !ContinuousOffSignal())
                {
                    int remaining = AdmissionWaitMilliseconds - (int)timer.ElapsedMilliseconds;
                    if (remaining <= 0) return false;
                    Monitor.Wait(viewAdmissionGate, Math.Min(remaining, 10));
                }
                if (ContinuousOffSignal()) return false;
                ownerCommandInProgress = true;
                return true;
            }
        }

        private void ExitOwnerCommand()
        {
            lock (viewAdmissionGate) ownerCommandInProgress = false;
        }

        private void PublishSlideShowLifecycle()
        {
            SlideShowObservationStamp stamp = slideShowSession.Capture();
            slideShowSession.Publish(stamp,
                PresentationDescriptorValue.CreateStatus("Unavailable", stamp.Binding), "Unknown");
        }

        private static int ResolveWindowProcessId(IntPtr window)
        {
            try
            {
                uint processId;
                GetWindowThreadProcessId(window, out processId);
                return processId > int.MaxValue ? 0 : (int)processId;
            }
            catch
            {
                return 0;
            }
        }

        private void RequestPresentationDescriptorRefresh()
        {
            Interlocked.Exchange(ref presentationDescriptorRefreshPending, 1);
            slideShowOwner.Wake();
        }

        private void InvalidatePresentationDescriptor()
        {
            long revision = Interlocked.Increment(ref presentationBindingRevision);
            stablePresentationTopology = null;
            stablePresentationTopologySession = 0;
            slideShowSession.InvalidateBinding(revision);
            PublishSlideShowLifecycle();
            lock (presentationDescriptorLock)
            {
                presentationDescriptorCache =
                    PresentationDescriptorValue.CreateStatus("Unavailable", revision);
            }
            RequestPresentationDescriptorRefresh();
            nextPresentationDescriptorRefreshUtc = DateTime.MinValue;
            presentationDescriptorRetryUtc = DateTime.MaxValue;
            Interlocked.Exchange(ref slideShowHwndCache, 0);
            Interlocked.Exchange(ref slideNameCache, string.Empty);
        }

        private void RefreshPresentationDescriptorIfNeeded(bool force)
        {
            DateTime now = DateTime.UtcNow;
            int pending = Interlocked.Exchange(
                ref presentationDescriptorRefreshPending, 0);
            if (!force && pending == 0 && now < nextPresentationDescriptorRefreshUtc &&
                now < presentationDescriptorRetryUtc) return;

            long revision = Interlocked.Read(ref presentationBindingRevision);
            SlideShowObservationStamp stamp = slideShowSession.Capture();
            if (stamp.Lifecycle != "Active")
            {
                PublishSlideShowLifecycle();
                lock (presentationDescriptorLock)
                    presentationDescriptorCache = PresentationDescriptorValue.CreateStatus("Unavailable", revision);
                nextPresentationDescriptorRefreshUtc = now.AddSeconds(3);
                presentationDescriptorRetryUtc = DateTime.MaxValue;
                return;
            }

            long catchUpPressId;
            if (!TryEnterOwnerView(out catchUpPressId))
            {
                using (PptPerfTrace.Begin("descriptor-yield", stamp)) { }
                Interlocked.Exchange(ref presentationDescriptorRefreshPending, 1);
                return;
            }

            string pageStatus = "Unknown";
            PresentationDescriptorValue candidate;
            bool requiresFull;
            try { candidate = ReadPresentationDescriptor(stamp, revision, out pageStatus, out requiresFull); }
            catch (Exception error)
            {
                if (!IsDisconnectedComObject(error)) throw;
                MarkBindingDisconnected(stamp);
                stablePresentationTopology = null;
                Interlocked.Exchange(ref showObservationPending, 1);
                RequestPresentationDescriptorRefresh();
                return;
            }
            finally { ExitOwnerView(); }
            if (!slideShowSession.IsCurrent(stamp))
            {
                RequestPresentationDescriptorRefresh();
                return;
            }

            // Busy 仍待重试；没有文稿身份的降级发布也能确认 owner 已补做。
            long settled = candidate.status != "TransientBusy" && catchUpPressId == continuousObservedPressId &&
                stamp.Session == continuousObservedStamp.Session && stamp.Binding == continuousObservedStamp.Binding &&
                stamp.Generation == continuousObservedStamp.Generation ? catchUpPressId : 0;
            if (!slideShowSession.Publish(stamp, candidate, pageStatus, settled))
            {
                RequestPresentationDescriptorRefresh();
                return;
            }
            if (settled != 0)
            {
                lock (viewAdmissionGate)
                    if (continuousCatchUpPressId == settled) continuousCatchUpPressId = 0;
            }

            lock (presentationDescriptorLock)
            {
                if (revision != Interlocked.Read(ref presentationBindingRevision) ||
                    !slideShowSession.IsCurrent(stamp)) return;
                // 旧稳定画面由 native 保留；两个 getter 都发布本次证据，不能将旧页冒充 Valid。
                presentationDescriptorCache = candidate.Clone();
            }
            if (requiresFull && candidate.status == "StableSlideIds")
            {
                stablePresentationTopology = candidate.Clone();
                stablePresentationTopologySession = stamp.Session;
            }
            nextPresentationDescriptorRefreshUtc = now.AddSeconds(3);
            presentationDescriptorRetryUtc = candidate.status == "TransientBusy"
                ? now.AddMilliseconds(100) : DateTime.MaxValue;
            Interlocked.Exchange(ref slideShowHwndCache, candidate.slideShowHwnd);
            if (candidate.status != "TransientBusy")
            {
                string caption = string.Empty;
                try { using (PptPerfTrace.Begin("caption", stamp)) caption = Convert.ToString(ReadScalar((object)pptApplication, "Caption"), CultureInfo.InvariantCulture); }
                catch { }
                string name = candidate.fullName + "\n" + caption;
                Interlocked.Exchange(ref slideNameCache,
                    Encoding.UTF8.GetByteCount(name) <= 32768 ? name : string.Empty);
            }
        }

        private PresentationDescriptorValue ReadPresentationDescriptor(SlideShowObservationStamp stamp,
            long revision, out string pageStatus, out bool requiresFull)
        {
            pageStatus = "Unknown";
            PresentationDescriptorValue stable = stablePresentationTopology;
            bool sameObservation = observedShow.Session == stamp.Session && observedShow.Binding == stamp.Binding &&
                observedShow.Generation == stamp.Generation;
            // 同一文稿结束后可另存再放映，不能仅凭 binding 沿用上一场的身份与拓扑。
            requiresFull = stable == null || stablePresentationTopologySession != stamp.Session ||
                stable.bindingRevision != revision || (sameObservation && observedHwnd != stable.slideShowHwnd) ||
                stable.status != "StableSlideIds" || stable.slideIds == null ||
                stable.totalPage <= 0 || stable.slideIds.Length != stable.totalPage;
            PresentationDescriptorValue candidate = null;
            if (!requiresFull)
            {
                long started = Stopwatch.GetTimestamp();
                using (PptPerfTrace.Begin("descriptor-fast", stamp))
                candidate = presentationDescriptorReader.ReadFastShow(
                    (object)pptActivePresentation, (object)pptSlideShowWindow,
                    stable, out pageStatus, out requiresFull);
                TracePptOwnerDiagnostic("fast session=" + stamp.Session.ToString(CultureInfo.InvariantCulture) +
                    " binding=" + revision.ToString(CultureInfo.InvariantCulture) +
                    " result=" + (requiresFull ? "RequiresFull" : candidate.status) +
                    " full=" + (requiresFull ? 1 : 0) +
                    " ms=" + DiagnosticMilliseconds(started).ToString("F3", CultureInfo.InvariantCulture));
            }
            int fastPage = candidate == null ? 0 : (pageStatus == "EndScreen" ? -1 : candidate.currentPage);
            int fastTotal = candidate == null ? 0 : candidate.totalPage;
            if (requiresFull)
            {
                // 一旦当前证据与缓存冲突，失败或 busy 的完整读取也不能让可疑缓存重新变成 fast 依据。
                stablePresentationTopology = null;
                long started = Stopwatch.GetTimestamp();
                using (PptPerfTrace.Begin("descriptor-full", stamp))
                candidate = presentationDescriptorReader.ReadShow(
                    (object)pptApplication, (object)pptActivePresentation,
                    (object)pptSlideShowWindow, revision, out pageStatus);
                TracePptOwnerDiagnostic("full session=" + stamp.Session.ToString(CultureInfo.InvariantCulture) +
                    " binding=" + revision.ToString(CultureInfo.InvariantCulture) +
                    " pages=" + candidate.totalPage.ToString(CultureInfo.InvariantCulture) +
                    " result=" + candidate.status +
                    " ms=" + DiagnosticMilliseconds(started).ToString("F3", CultureInfo.InvariantCulture));
            }
            else if (candidate != null)
            {
                // 同场 fast 复用拓扑，不复用可能已更新或暂时缺失的窗口锚点。
                candidate.slideShowHwnd = sameObservation ? observedHwnd : stamp.Window;
                if (candidate.slideShowHwnd == 0) candidate.applicationProcessId = 0;
            }

            // 翻页可能发生在任意两次 COM 调用之间。相互矛盾的观察不能拼成可写目标。
            int page = pageStatus == "EndScreen" ? -1 : candidate.currentPage;
            bool fastConflict = requiresFull && fastPage != 0 && page != 0 &&
                (fastPage != page || (fastTotal > 0 && candidate.totalPage > 0 && fastTotal != candidate.totalPage));
            bool ownerConflict = sameObservation && ((page != 0 &&
                (observedPage != page || (candidate.totalPage > 0 && observedTotal != candidate.totalPage))) ||
                (observedPage == -1 && fastPage > 0));
            if (fastConflict || ownerConflict)
            {
                pageStatus = !fastConflict && observedPage == -1 && page == -1 ? "EndScreen" : "Unknown";
                Interlocked.Exchange(ref showObservationPending, 1);
                RequestPresentationDescriptorRefresh();
                return PresentationDescriptorValue.CreateStatus("Unavailable", revision);
            }
            // 同一轮已核实结束，独立重读暂忙时保留控制语义。只用本轮总数，绝不补入旧拓扑。
            if (sameObservation && observedPage == -1 && page == 0 && candidate.status == "TransientBusy")
            {
                pageStatus = "EndScreen";
                candidate.totalPage = Math.Max(0, observedTotal);
            }
            return candidate;
        }

        // 仅取纯值快照和弱对象标识，不能为诊断额外读取 Office 或增加 COM 引用。
        private void TraceComState(string stage, string reason)
        {
            if (!PptComDiagnostics.Enabled) return;
            try
            {
                SlideShowObservationStamp stamp = slideShowSession.Capture();
                PptComDiagnostics.Event(stage, "owner=" + PptComDiagnostics.Reference(this) +
                    " reason=" + reason + " binding=" + Interlocked.Read(ref presentationBindingRevision) +
                    " session=" + stamp.Session + " generation=" + stamp.Generation +
                    " lifecycle=" + stamp.Lifecycle + " hwnd=" + stamp.Window +
                    " app=" + PptComDiagnostics.Reference((object)pptApplication) +
                    " presentation=" + PptComDiagnostics.Reference((object)pptActivePresentation) +
                    " window=" + PptComDiagnostics.Reference((object)pptSlideShowWindow) +
                    " events=" + (bindingEvents ? 1 : 0) + " pending_cp=" + ComEventRetirementRegistry.PendingCount);
            }
            catch { }
        }

        // 过程函数
        private void ReleaseRotTemporary(object value)
        {
            if (rotTemporaryReleaser == null) ReleaseMarshalObject(value);
            else
            {
                try { rotTemporaryReleaser(value); } catch { }
            }
        }
        private void CleanUpLoopObjects(IBindCtx bindCtx, IMoniker moniker, object comObject)
        {
            ReleaseRotTemporary(comObject);
            ReleaseRotTemporary(moniker);
            ReleaseRotTemporary(bindCtx);
        }
        private void SafeRelease(object comObj)
        {
            try { presentationAccessor.Release(comObj); }
            catch { }
        }
        private static void ReleaseMarshalObject(object comObj)
        {
            if (comObj == null) return;

            if (Marshal.IsComObject(comObj))
            {
                try
                {
                    PptComDiagnostics.Release(comObj, "ROT");
                }
                catch { }
            }
        }
        private void UnbindEvents()
        {
            using (PptPerfTrace.Begin("cleanup-unbind"))
            {
                ComEventConnection connection = eventConnection;
                eventConnection = null;
                if (connection != null)
                {
                    using (PptPerfTrace.Begin("cleanup-event-deactivate")) connection.Deactivate();
                    bool disconnected;
                    // 只计时原连接点解绑；不新增 COM 读取，也不改变失败 lease 的转移。
                    using (PptPerfTrace.Begin("cleanup-event-disconnect")) disconnected = connection.TryDisconnect();
                    if (!disconnected)
                        using (PptPerfTrace.Begin("cleanup-event-retire")) ComEventRetirementRegistry.Retire(connection);
                }
                bindingEvents = false;
                forcePolling = true;
            }
        }
        private void RetryRetiredEventConnections()
        {
            ComEventRetirementRegistry.Retry();
        }
        private unsafe void FullCleanup(bool final = false)
        {
            // final 与重绑分开标记；仅包裹原清理，不改变顺序、取得或释放次数。
            using (PptPerfTrace.Begin(final ? "cleanup-final" : "cleanup-rebind"))
            {
                TraceComState("cleanup.begin", final ? "final" : "rebind");
                InvalidateContinuousNavigation(final);
                // 先让 native 无法消费旧 binding，再解绑事件和释放长期 RCW。
                using (PptPerfTrace.Begin("cleanup-invalidate"))
                {
                    InvalidatePresentationDescriptor();
                }
                using (PptPerfTrace.Begin("cleanup-annotation-reset"))
                lock (annotationToolLock)
                {
                    annotationToolSession = annotationToolBinding = annotationToolWindow = 0;
                    annotationToolCache = SlideShowAnnotationToolNone;
                }
                UnbindEvents();

                // 诊断输出失败也不能中断 COM 根引用的确定性清理。
                using (PptPerfTrace.Begin("cleanup-message-before"))
                    ManagedLog.Channel(ManagedLog.LevelDebug, "try CLEAN");

                // owner 已停止旧请求；每个 root 只配平本模块持有的一次取得，不清空共享 RCW 计数。
                // 翻页直连可能正借用放映窗口：释放与清空 root 须等它结束（锁内不做其他 COM 读取）。
                lock (rootGate)
                {
                    using (PptPerfTrace.Begin("cleanup-release-window")) SafeRelease((object)pptSlideShowWindow);
                    using (PptPerfTrace.Begin("cleanup-release-presentation")) SafeRelease((object)pptActivePresentation);
                    using (PptPerfTrace.Begin("cleanup-release-application")) SafeRelease((object)pptApplication);

                    using (PptPerfTrace.Begin("cleanup-reset-roots"))
                    {
                        pptSlideShowWindow = null;
                        pptActivePresentation = null;
                        pptApplication = null;
                    }
                }

                // 重置指针为 -1 (外部程序约定的结束标志)
                using (PptPerfTrace.Begin("cleanup-reset-pages"))
                try
                {
                    *pptTotalPage = -1;
                    *pptCurrentPage = -1;
                }
                catch { }

                // 显式释放 COM 引用后强制 GC，保留原有 Office/WPS 资源清理收尾。
                TraceComState("gc.begin", final ? "final" : "rebind");
                GC.Collect();
                GC.WaitForPendingFinalizers();
                GC.Collect();
                TraceComState("gc.end", final ? "final" : "rebind");
                PptComDiagnostics.Summary(final ? "cleanup-final" : "cleanup-rebind");

                using (PptPerfTrace.Begin("cleanup-message-after"))
                    ManagedLog.Channel(ManagedLog.LevelDebug, "CLEAN!");
            }
        }
        private static bool IsBusyComErrorCode(int errorCode)
        {
            uint hr = unchecked((uint)errorCode);
            return hr == 0x8001010A || hr == 0x800AC472 || hr == 0x80010001;
        }
        private static bool TryGetBusyComErrorCode(Exception ex, out uint errorCode)
        {
            while (ex != null)
            {
                COMException comEx = ex as COMException;
                if (comEx != null && IsBusyComErrorCode(comEx.ErrorCode))
                {
                    errorCode = unchecked((uint)comEx.ErrorCode);
                    return true;
                }

                ex = ex.InnerException;
            }

            errorCode = 0;
            return false;
        }
        private static int CoerceToInt(object value, int fallbackValue = int.MinValue)
        {
            if (value == null) return fallbackValue;

            try
            {
                return Convert.ToInt32(value);
            }
            catch
            {
                return fallbackValue;
            }
        }
        private static string CoerceToText(object value)
        {
            if (value == null) return string.Empty;

            try
            {
                return Convert.ToString(value) ?? string.Empty;
            }
            catch
            {
                return string.Empty;
            }
        }
        private static bool HasSlideShowPointerName(object value, params string[] names)
        {
            string text = CoerceToText(value);
            if (string.IsNullOrWhiteSpace(text)) return false;

            foreach (string name in names)
            {
                if (string.Equals(text, name, StringComparison.OrdinalIgnoreCase) ||
                    text.EndsWith("." + name, StringComparison.OrdinalIgnoreCase))
                {
                    return true;
                }
            }

            return false;
        }
        // 判断函数
        private static bool AreComObjectsEqual(object o1, object o2)
        {
            if (o1 == null || o2 == null) return false;
            if (ReferenceEquals(o1, o2)) return true; // 优化：引用相等直接返回

            IntPtr pUnk1 = IntPtr.Zero;
            IntPtr pUnk2 = IntPtr.Zero;
            try
            {
                pUnk1 = Marshal.GetIUnknownForObject(o1);
                pUnk2 = Marshal.GetIUnknownForObject(o2);
                return pUnk1 == pUnk2;
            }
            catch { return false; }
            finally
            {
                if (pUnk1 != IntPtr.Zero) Marshal.Release(pUnk1);
                if (pUnk2 != IntPtr.Zero) Marshal.Release(pUnk2);
            }
        }
        private static string NormalizePresentationFullNameForCompare(string fullName)
        {
            if (string.IsNullOrWhiteSpace(fullName)) return "";
            return fullName.Trim();
        }
        private string TryGetPresentationFullNameForCompare(object presentationObj)
        {
            if (presentationObj == null) return "";

            try
            {
                object value = ReadScalar(presentationObj, "FullName");
                return NormalizePresentationFullNameForCompare(Convert.ToString(value, CultureInfo.InvariantCulture));
            }
            catch
            {
                return "";
            }
        }
        private string TryGetActivePresentationFullNameForCompare(object applicationObj)
        {
            if (applicationObj == null) return "";

            object activePresentation = null;

            try
            {
                activePresentation = presentationAccessor.GetProperty(applicationObj, "ActivePresentation");
                return TryGetPresentationFullNameForCompare(activePresentation);
            }
            catch
            {
                return "";
            }
            finally
            {
                // 相同 identity 仍是本次新取得；这里只比较，从未转移给 root。
                SafeRelease(activePresentation);
            }
        }
        private bool TryGetActiveSlideShowHwndForCompare(object applicationObj, out IntPtr hwnd)
        {
            hwnd = IntPtr.Zero;
            if (applicationObj == null) return false;

            object activePresentation = null;
            object slideShowWindow = null;

            try
            {
                activePresentation = presentationAccessor.GetProperty(applicationObj, "ActivePresentation");
                if (activePresentation == null) return false;

                slideShowWindow = presentationAccessor.GetProperty(activePresentation, "SlideShowWindow");
                hwnd = GetPptHwndFromSlideShowWindow(slideShowWindow);
                return hwnd != IntPtr.Zero;
            }
            catch
            {
                return false;
            }
            finally
            {
                SafeRelease(slideShowWindow);
                SafeRelease(activePresentation);
            }
        }
        private bool ShouldKeepCurrentBindingForSamePresentation(object bestApp)
        {
            IntPtr currentHwnd = GetPptHwndFromSlideShowWindow((object)pptSlideShowWindow);
            IntPtr bestHwnd;

            if (currentHwnd != IntPtr.Zero && TryGetActiveSlideShowHwndForCompare(bestApp, out bestHwnd))
            {
                return currentHwnd == bestHwnd;
            }

            string currentFullName = TryGetPresentationFullNameForCompare((object)pptActivePresentation);
            string bestFullName = TryGetActivePresentationFullNameForCompare(bestApp);

            if (currentFullName.Length == 0 || bestFullName.Length == 0) return false;
            return string.Equals(currentFullName, bestFullName, StringComparison.OrdinalIgnoreCase);
        }
        private bool IsSlideShowWindowActive(object sswObj)
        {
            try
            {
                dynamic ssw = sswObj;

                // 1. 获取前台窗口 (用户当前正在操作的窗口)
                IntPtr foregroundHwnd = GetForegroundWindow();
                if (foregroundHwnd == IntPtr.Zero) return false;

                // 获取前台窗口的 PID
                uint fgPid;
                GetWindowThreadProcessId(foregroundHwnd, out fgPid);

                // 2. 获取 COM App 对象的 PID
                IntPtr sswHwnd = IntPtr.Zero;
                try
                {
                    sswHwnd = GetPptHwndFromSlideShowWindow(sswObj);
                    // sswHwnd = GetSlideShowWindowHwnd(ssw);
                }
                catch { return false; }
                if (sswHwnd == IntPtr.Zero) return false;

                uint sswPid;
                GetWindowThreadProcessId(sswHwnd, out sswPid);

                // 匹配
                if (fgPid == sswPid) return true;

                // WPS 跨进程判定
                try
                {
                    using (Process fgProc = Process.GetProcessById((int)fgPid))
                    using (Process appProc = Process.GetProcessById((int)sswPid))
                    {
                        string fgName = fgProc.ProcessName.ToLower();
                        string appName = appProc.ProcessName.ToLower();

                        if (fgName.StartsWith("wps") && appName.StartsWith("wpp"))
                        {
                            return true;
                        }
                    }
                }
                catch (Exception ex)
                {
                    ManagedLog.Channel(ManagedLog.LevelWarn, $"  Process Name Check Failed: {ex.Message}");
                }

                return false;
            }
            catch
            {
                return false;
            }
        }
        private static bool LooksLikePresentationFile(string displayName)
        {
            if (string.IsNullOrEmpty(displayName))
                return false;

            string[] PptLikeExtensions = new[]
            {
            ".pptx", ".pptm", ".ppt",
            ".ppsx", ".ppsm", ".pps",
            ".potx", ".potm", ".pot",
            ".dps", ".dpt",
        };

            string lower = displayName.ToLowerInvariant();
            foreach (var ext in PptLikeExtensions)
            {
                if (lower.Contains(ext))
                    return true;
            }
            return false;
        }
        private static string[] GetApplicationMonikersFromProgIds()
        {
            string[] ApplicationProgIds = new[]
            {
                "PowerPoint.Application",
                "KWPP.Application",
                "Wpp.Application",
                "WPP.Application",
            };

            List<string> monikers = new List<string>();

            foreach (string progId in ApplicationProgIds)
            {
                Guid clsid;
                if (CLSIDFromProgID(progId, out clsid) == 0 && clsid != Guid.Empty)
                {
                    string moniker = "!" + clsid.ToString("B").ToUpperInvariant();
                    if (!ContainsMoniker(monikers, moniker))
                    {
                        monikers.Add(moniker);
                    }
                }
            }

            return monikers.ToArray();
        }
        private static bool ContainsMoniker(IEnumerable<string> monikers, string displayName)
        {
            if (monikers == null || string.IsNullOrEmpty(displayName))
                return false;

            foreach (string moniker in monikers)
            {
                if (string.Equals(displayName, moniker, StringComparison.OrdinalIgnoreCase))
                    return true;
            }

            return false;
        }
        private static bool IsFallbackApplicationMoniker(string displayName)
        {
            string[] FallbackApplicationMonikers = new[]
            {
                "!{91493441-5A91-11CF-8700-00AA0060263B}",
                "!{44720441-94BF-4940-926D-4F38FECF2A48}",
            };

            return ContainsMoniker(FallbackApplicationMonikers, displayName);
        }
        // 回调参数属于事件适配器的借用；只发提示，不跨回调持有或释放 WnObj。
        private void SlideShowChange(long binding)
        {
            // SlideShowNextSlide 在换页前触发（上一页同样触发，只推进动画不触发）：
            // 立即发布同场待定，native 按同场 busy 只暂停墨迹输入，直到 owner 观察到新页。
            slideShowSession.MarkPagePending(binding);
            Interlocked.Exchange(ref showObservationPending, 1);
            RequestPresentationDescriptorRefresh();
        }
        private void SlideShowBegin(object WnObj)
        {
            slideShowSession.PageChanged();
            Interlocked.Exchange(ref showObservationPending, 1);
            RequestPresentationDescriptorRefresh();
        }
        private void SlideShowShowEnd(object WnObj)
        {
            // Begin/End 也可能迟到；事件只废弃在途结果，真正生命周期由 owner 的 fresh 观测认定。
            slideShowSession.PageChanged();
            Interlocked.Exchange(ref showObservationPending, 1);
            RequestPresentationDescriptorRefresh();
        }
        private void PresentationBeforeClose(object WnObj, ref bool cancel)
        {
            // 关闭通知也不能在回调内解绑/释放正在使用的 root。
            slideShowSession.PageChanged();
            Interlocked.Exchange(ref showObservationPending, 1);
            RequestPresentationDescriptorRefresh();
        }

        private void DispatchBoundEvent(long binding, int kind)
        {
            // cleanup 在解绑前推进 binding；旧连接点重入的通知不能污染新 binding。
            if (PptComDiagnostics.Enabled)
                PptComDiagnostics.QueueOfficeEvent(binding, Interlocked.Read(ref presentationBindingRevision), kind);
            if (binding != Interlocked.Read(ref presentationBindingRevision)) return;
            if (kind == 2013) SlideShowChange(binding);
            else if (kind == 2011) SlideShowBegin(null);
            else if (kind == 2014) SlideShowShowEnd(null);
            else if (kind == 2025)
            {
                slideShowSession.PageChanged();
                Interlocked.Exchange(ref showObservationPending, 1);
                RequestPresentationDescriptorRefresh();
            }
        }

        private void BindEvents()
        {
            UnbindEvents();
            RetryRetiredEventConnections();
            // 仅复测无事件的轮询路径。保留应用和文稿绑定，沿用 UnbindEvents 的轮询状态。
            if (Environment.GetEnvironmentVariable("INKEYS_PPT_FORCE_POLLING") == "1")
            {
                ManagedLog.Write(ManagedLog.LevelInfo, "[PptCOM] events=0 polling=1 reason=forced");
                return;
            }
            // 外部持续拒绝解除时限制待清理连接，不让反复重绑累积无界工作；基础轮询继续运行。
            if (ComEventRetirementRegistry.PendingCount >= 8) return;
            try
            {
                long binding = Interlocked.Read(ref presentationBindingRevision);
                eventConnection = ComEventConnection.Connect((object)pptApplication,
                    dispId => DispatchBoundEvent(binding, dispId));
                bindingEvents = true;
                forcePolling = false;
            }
            catch (Exception error)
            {
                ManagedLog.Channel(ManagedLog.LevelWarn, "[PptCOM] events=0 polling=1 hr=0x" + ComFailure.ErrorCode(error).ToString("X8"));
            }
            finally
            {
                ManagedLog.Channel(ManagedLog.LevelInfo, "[PptCOM] events=" + (bindingEvents ? 1 : 0) +
                    " polling=" + (forcePolling ? 1 : 0));
            }
        }

        // 获取函数
        private static void TraceRotScan(string message)
        {
            ManagedLog.Channel(ManagedLog.LevelDebug, message); // 诊断失败不能让未转移的 best 失去释放路径。
        }

        private object GetAnyActivePowerPoint(object targetApp, out int bestPriority, out int targetPriority)
        {
            return ScanActivePowerPoint(targetApp, out bestPriority, out targetPriority);
        }
        private object ScanActivePowerPoint(object targetApp,
            out int bestPriority, out int targetPriority)
        {
            IRunningObjectTable rot = null;
            IEnumMoniker enumMoniker = null;

            object bestApp = null;

            bestPriority = 0;
            targetPriority = 0;
            int highestPriority = 0;

            System.Collections.Generic.List<object> foundAppObjects = new System.Collections.Generic.List<object>();

            try
            {
                int hr = runningObjectTableProvider == null
                    ? GetRunningObjectTable(0, out rot) : runningObjectTableProvider(out rot);
                PptComDiagnostics.Acquired(rot, "ROT.table");
                if (hr != 0 || rot == null) return null;

                rot.EnumRunning(out enumMoniker);
                PptComDiagnostics.Acquired(enumMoniker, "ROT.enumerator");
                if (enumMoniker == null) return null;

                IMoniker[] moniker = new IMoniker[1];
                IntPtr fetched = IntPtr.Zero;
                string[] applicationMonikersFromProgIds = GetApplicationMonikersFromProgIds();

                while (enumMoniker.Next(1, moniker, fetched) == 0)
                {
                    IBindCtx bindCtx = null;
                    object comObject = null;

                    dynamic candidateApp = null;
                    string displayName = "Unknown";

                    dynamic activePres = null;
                    dynamic ssWindow = null;

                    // 标记当前 candidateApp 是否需要“保活”供后续去重对比
                    bool keepAlive = false;

                    try
                    {
                        PptComDiagnostics.Acquired(moniker[0], "ROT.moniker");
                        CreateBindCtx(0, out bindCtx);
                        PptComDiagnostics.Acquired(bindCtx, "ROT.bind-context");
                        moniker[0].GetDisplayName(bindCtx, null, out displayName);

                        bool looksLikePresentationFile = LooksLikePresentationFile(displayName);
                        bool isApplicationMoniker = ContainsMoniker(applicationMonikersFromProgIds, displayName);
                        if (!isApplicationMoniker)
                        {
                            isApplicationMoniker = IsFallbackApplicationMoniker(displayName);
                        }

                        if (looksLikePresentationFile || isApplicationMoniker)
                        {
                            rot.GetObject(moniker[0], out comObject);
                            PptComDiagnostics.Acquired(comObject, "ROT.object");
                            if (comObject != null)
                            {
                                if (isApplicationMoniker)
                                {
                                    candidateApp = comObject;
                                    comObject = null;
                                }
                                else
                                {
                                    // 尝试通过 Presentation 对象获取 Application
                                    try
                                    {
                                        object appObj = presentationAccessor.GetProperty(comObject, "Application");
                                        candidateApp = appObj;
                                    }
                                    catch { }
                                }
                            }
                            else { }
                        }

                        // COM 对象去重检查
                        bool isDuplicate = false;
                        if (candidateApp != null)
                        {
                            foreach (var processedApp in foundAppObjects)
                            {
                                if (AreComObjectsEqual((object)candidateApp, processedApp))
                                {
                                    isDuplicate = true;

                                    TraceRotScan("  -> [Deduplication] Skip: This COM instance was already scanned.");
                                    break;
                                }
                            }

                            if (!isDuplicate)
                            {
                                // 如果不是重复项，加入列表并标记保活
                                // 注意：必须保持此引用有效，后续循环才能进行对比
                                foundAppObjects.Add(candidateApp);
                                keepAlive = true;
                            }
                        }

                        if (candidateApp != null && !isDuplicate)
                        {
                            int currentPriority = 0;
                            bool isTarget = false;

                            // 1. 检查是否是 Target
                            if (targetApp != null && AreComObjectsEqual((object)candidateApp, targetApp))
                            {
                                isTarget = true;
                            }

                            // 2. 计算优先级
                            try
                            {
                                // 尝试获取 ActivePresentation
                                try
                                {
                                    activePres = presentationAccessor.GetProperty((object)candidateApp, "ActivePresentation");
                                }
                                catch { }

                                if (activePres != null)
                                {
                                    currentPriority = 1;

                                    // 检查 SlideShowWindows
                                    try
                                    {
                                        ssWindow = presentationAccessor.GetProperty((object)activePres, "SlideShowWindow");
                                    }
                                    catch
                                    {
                                    }

                                    if (ssWindow != null)
                                    {
                                        currentPriority = 2;

                                        try
                                        {
                                            // 判定 Active
                                            // MS PPT 返回 int (-1), WPS 可能返回 bool (true)
                                            bool isActive = false;
                                            try
                                            {
                                                object val = ReadScalar((object)ssWindow, "Active");
                                                if (val is int && (int)val == -1) isActive = true; // MsoTriState.msoTrue
                                                else if (val is bool && (bool)val == true) isActive = true;
                                            }
                                            catch { }

                                            if (isActive)
                                            {
                                                currentPriority = 3;
                                            }
                                            else
                                            {
                                                // 针对 WPP 的 Active 在非全屏播放下不一定生效的情况
                                                if (IsSlideShowWindowActive(ssWindow))
                                                {
                                                    TraceRotScan("  [Fix] App process has focus via PID check. Upgrading priority to 3.");

                                                    currentPriority = 3;
                                                }
                                            }
                                        }
                                        catch { }
                                    }
                                }
                            }
                            catch (Exception ex)
                            {
                                TraceRotScan($"Check Priority Error: {ex.Message}");
                            }

                            // 3. 更新 Target Priority
                            if (isTarget)
                            {
                                targetPriority = currentPriority;
                            }

                            // 4. 更新 Best App
                            if (currentPriority > 0)
                            {
                                if (currentPriority > highestPriority)
                                {
                                    highestPriority = currentPriority;

                                    // 列表持有取得；best 只是选择，替换 best 不能提前释放列表项。
                                    bestApp = candidateApp;
                                }
                            }

                            TraceRotScan($"{displayName}: {currentPriority}");
                        }
                    }
                    catch (Exception ex)
                    {
                        TraceRotScan($"Loop Error: {ex.Message}");
                    }
                    finally
                    {
                        SafeRelease(ssWindow);
                        SafeRelease(activePres);

                        // 如果是为了去重而暂存在列表中的新对象，不要在这里释放
                        // 如果是重复对象(keepAlive=false)，或者出现异常没加入列表，则正常释放
                        // bestApp 仍只是列表别名，最终只转移获胜项的一笔取得。
                        if (!keepAlive)
                        {
                            SafeRelease(candidateApp);
                        }

                        CleanUpLoopObjects(bindCtx, moniker[0], comObject);
                    }
                }

                bestPriority = highestPriority;
            }
            catch (Exception ex)
            {
                TraceRotScan($"ROT Scan Critical Error: {ex.Message}");
            }
            finally
            {
                // 清理去重列表中的 COM 对象
                if (foundAppObjects != null)
                {
                    foreach (var cachedApp in foundAppObjects)
                    {
                        // 关键：如果这个对象最终成为了 bestApp，千万不能释放，因为我们要返回它
                        if (bestApp != null && ReferenceEquals(cachedApp, bestApp))
                            continue;

                        SafeRelease(cachedApp);
                    }
                    foundAppObjects.Clear();
                }

                ReleaseRotTemporary(enumMoniker);
                ReleaseRotTemporary(rot);
            }

            PptComDiagnostics.Transfer(bestApp, "ROT.selected");
            return bestApp;
        }
        private void MaintainBinding()
        {
            int bestPriority, targetPriority;
            object bestApp;
            using (PptPerfTrace.Begin("rot"))
                bestApp = ScanActivePowerPoint((object)pptApplication,
                    out bestPriority, out targetPriority);
            try
            {
                bool rebind = bestApp != null && (pptApplication == null || pptActivePresentation == null);
                if (!rebind && bestApp != null && bestPriority > targetPriority &&
                    !AreComObjectsEqual((object)pptApplication, bestApp))
                    rebind = !ShouldKeepCurrentBindingForSamePresentation(bestApp);
                if (!rebind) return;
                FullCleanup();
                pptApplication = bestApp;
                PptComDiagnostics.Transfer((object)pptApplication, "root.application");
                bestApp = null; // 唯一一次所有权转移，其余 ROT 返回即使同 identity 仍由 finally 配平。
                pptActivePresentation = presentationAccessor.GetProperty((object)pptApplication, "ActivePresentation");
                PptComDiagnostics.Transfer((object)pptActivePresentation, "root.presentation");
                BindEvents();
                Interlocked.Exchange(ref showObservationPending, 1);
            }
            finally { SafeRelease(bestApp); }
        }

        internal static bool IsMissingComMember(Exception error)
        {
            while (error != null)
            {
                var com = error as COMException;
                if (error is MissingMemberException ||
                    error is Microsoft.CSharp.RuntimeBinder.RuntimeBinderException ||
                    (com != null && (com.ErrorCode == unchecked((int)0x80020003) ||
                        com.ErrorCode == unchecked((int)0x80020006)))) return true;
                error = error.InnerException;
            }
            return false;
        }

        internal static int? ParseShowState(object value)
        {
            // 部分 dynamic 提供方在 DISP_E_MEMBERNOTFOUND 时返回 null。
            if (value == null) return null;
            int state = Convert.ToInt32(value, CultureInfo.InvariantCulture);
            if (state < 1 || state > 5) throw new InvalidOperationException("Invalid show state");
            return state;
        }

        // 仅 View.Slide 本身取不到时沿用 -1/N。忙碌、断连和成员缺失不能证明已经到达结束页。
        internal static bool IsUnavailableShowSlide(COMException error, int? state)
        {
            uint code;
            // 只在运行中或确实没有 State 成员时兼容宿主的普通取页失败。
            // RPC、Win32、类型库及分派契约错误不能解释为没有当前 Slide。
            uint hr = unchecked((uint)error.ErrorCode);
            uint facility = (hr >> 16) & 0x1fff;
            if (facility == 1 || facility == 7 || (facility == 2 && hr != 0x80020009) ||
                hr == 0x80004001 || hr == 0x80004002 || hr == 0x80004003 || hr == 0x80004004) return false;
            return (!state.HasValue || state == 1) && !IsMissingComMember(error) &&
                !IsDisconnectedComObject(error) && !TryGetBusyComErrorCode(error, out code);
        }

        internal static bool IsDisconnectedComObject(Exception error)
        {
            while (error != null)
            {
                if (error is InvalidComObjectException) return true;
                var com = error as COMException;
                if (com != null && (com.ErrorCode == unchecked((int)0x80010108) ||
                    com.ErrorCode == unchecked((int)0x800401FD) ||
                    com.ErrorCode == unchecked((int)0x80010007) ||
                    com.ErrorCode == unchecked((int)0x80010012) ||
                    // 本机 COM 服务进程已不在。强制结束放映软件后首次调用为 800706BE，随后持续返回此码（WPS 12 实测）。
                    com.ErrorCode == unchecked((int)0x800706BA))) return true;
                error = error.InnerException;
            }
            return false;
        }

        private unsafe void MarkBindingDisconnected(SlideShowObservationStamp stamp)
        {
            TraceComState("binding.disconnected", "confirmed");
            if (!slideShowSession.ObserveWindow(stamp,
                Interlocked.Read(ref presentationBindingRevision), false, false, 0)) return;
            *pptCurrentPage = *pptTotalPage = -1;
            Interlocked.Exchange(ref slideShowHwndCache, 0);
            lock (presentationDescriptorLock)
                presentationDescriptorCache = PresentationDescriptorValue.CreateStatus("Unavailable", stamp.Binding);
            PublishSlideShowLifecycle();
        }

        private object ReadScalar(object target, string name)
        {
            object value = presentationAccessor.GetProperty(target, name);
            if (!presentationAccessor.IsComObject(value)) return value;
            SafeRelease(value);
            throw new InvalidCastException(name);
        }

        private void ObserveUnknown(SlideShowObservationStamp stamp)
        {
            slideShowSession.ObserveIfCurrent(stamp,
                Interlocked.Read(ref presentationBindingRevision), null, 0);
            RequestPresentationDescriptorRefresh();
        }

        private unsafe bool ObserveBoundShow()
        {
            SlideShowObservationStamp stamp = slideShowSession.Capture();
            long binding = Interlocked.Read(ref presentationBindingRevision);
            object activePresentation = null;
            object freshWindow = null;
            object showPresentation = null;
            PptPerfSpan perf = PptPerfTrace.Begin("observe", stamp);
            try
            {
                // 子阶段只包住原有读取与释放，不为计时增加或重复 COM 取得。
                try
                {
                    using (PptPerfTrace.Begin("observe-active-presentation"))
                        activePresentation = presentationAccessor.GetProperty((object)pptApplication, "ActivePresentation");
                }
                catch (Exception error)
                {
                    uint code;
                    if (IsDisconnectedComObject(error) || TryGetBusyComErrorCode(error, out code)) throw;
                    // 关闭最后文稿时 ActivePresentation 可先失效；独立文稿 Count=0 才确认关闭。
                    try
                    {
                        using (PptPerfTrace.Begin("observe-presentations-count"))
                            if (GetPresentationsCount((object)pptApplication) == 0)
                            { MarkBindingDisconnected(stamp); return false; }
                    }
                    catch (Exception countError) { if (IsDisconnectedComObject(countError)) throw; }
                    throw;
                }
                if (activePresentation == null)
                {
                    try
                    {
                        using (PptPerfTrace.Begin("observe-presentations-count"))
                            if (GetPresentationsCount((object)pptApplication) == 0) MarkBindingDisconnected(stamp);
                    }
                    catch { }
                    return false;
                }
                bool samePresentation;
                using (PptPerfTrace.Begin("observe-presentation-identity"))
                    samePresentation = AreComObjectsEqual(activePresentation, (object)pptActivePresentation);
                if (!samePresentation) { TraceComState("binding.changed", "active-presentation"); return false; }
                int showCount = -1;
                try { using (PptPerfTrace.Begin("observe-show-count")) showCount = GetSlideShowWindowsCount((object)pptApplication); }
                catch (Exception error) { if (!IsMissingComMember(error)) throw; }
                if (showCount == 0)
                {
                    using (PptPerfTrace.Begin("observe-session-commit"))
                    {
                        // Count=0 才是明确结束；先废弃场次，再释放旧窗口，不凭旧 Active 可读推断仍放映。
                        // 场次变化与清空窗口在同一次 rootGate 内完成，翻页直连锁内复核时两者一致。
                        // 锁顺序固定为 rootGate → 会话缓存 gate（与直连相同）；锁内只做纯值提交与释放。
                        if (slideShowSession.IsCurrent(stamp)) InvalidateContinuousNavigation(false);
                        lock (rootGate)
                        {
                            if (!slideShowSession.ObserveWindow(stamp, binding, false, false, 0)) return true;
                            object oldWindow = (object)pptSlideShowWindow;
                            pptSlideShowWindow = null;
                            using (PptPerfTrace.Begin("observe-retired-window-release")) SafeRelease(oldWindow);
                        }
                        *pptCurrentPage = *pptTotalPage = -1;
                        Interlocked.Exchange(ref slideShowHwndCache, 0);
                        PublishSlideShowLifecycle();
                    }
                    return true;
                }

                using (PptPerfTrace.Begin("observe-window-get"))
                    freshWindow = presentationAccessor.GetProperty(activePresentation, "SlideShowWindow");
                if (freshWindow == null) { ObserveUnknown(stamp); return true; }
                if (showCount < 0)
                {
                    // 旧提供方可能没有 Count；必须用本次 show 的文稿和 fresh View 证据保底。
                    using (PptPerfTrace.Begin("observe-window-presentation"))
                        showPresentation = presentationAccessor.GetProperty(freshWindow, "Presentation");
                    bool sameShowPresentation;
                    using (PptPerfTrace.Begin("observe-window-presentation-identity"))
                        sameShowPresentation = AreComObjectsEqual(showPresentation, activePresentation);
                    if (!sameShowPresentation)
                    { ObserveUnknown(stamp); return true; }
                }
                int total = -1;
                try
                {
                    using (PptPerfTrace.Begin("observe-total")) total = GetTotalSlideIndex(activePresentation);
                    if (total <= 0 || total > 10000) total = -1;
                }
                catch (Exception error)
                {
                    if (IsDisconnectedComObject(error)) throw;
                    // State=5 自身即可确认结束页，总数稍后补读。
                }
                int current = 0;
                int? viewState = null;
                long catchUpPressId;
                if (!TryEnterOwnerView(out catchUpPressId))
                {
                    using (PptPerfTrace.Begin("observe-view-yield", stamp))
                        ObserveWithoutView(stamp, activePresentation, freshWindow, total);
                    return true;
                }
                object view = null;
                try
                {
                    using (PptPerfTrace.Begin("observe-view-get"))
                        view = presentationAccessor.GetProperty(freshWindow, "View");
                    if (view == null) { ObserveUnknown(stamp); return true; }
                    try
                    {
                        using (PptPerfTrace.Begin("observe-view-state"))
                            viewState = ParseShowState(ReadScalar(view, "State"));
                    }
                    catch (Exception error) { if (!IsMissingComMember(error)) throw; }
                    if (viewState == 5) current = -1;
                    else if (total > 0)
                        using (PptPerfTrace.Begin("observe-current")) current = GetCurrentSlideIndexFromView(view, viewState);
                }
                catch (Exception error)
                {
                    // 有效窗口上的读页失败只暂停页身份。缺少窗口数时仍须本轮取得 View。
                    if (IsDisconnectedComObject(error) || (view == null && showCount < 0)) throw;
                    current = 0;
                }
                finally
                {
                    try { using (PptPerfTrace.Begin("observe-view-release")) SafeRelease(view); }
                    finally { ExitOwnerView(); }
                }
                if (current < -1 || (current != -1 && current > total)) current = 0;
                long hwnd;
                using (PptPerfTrace.Begin("observe-hwnd"))
                    hwnd = ResolveControlHwnd((object)pptApplication, activePresentation, freshWindow);
                if (!slideShowSession.IsCurrent(stamp))
                {
                    Interlocked.Exchange(ref showObservationPending, 1);
                    return true;
                }
                bool replaced;
                using (PptPerfTrace.Begin("observe-window-identity"))
                    replaced = !AreComObjectsEqual((object)pptSlideShowWindow, freshWindow);
                using (PptPerfTrace.Begin("observe-session-commit"))
                {
                    // 场次推进与换窗在同一次 rootGate 内完成：翻页直连锁内复核场次时，窗口一定属于该场次。
                    // 锁顺序固定为 rootGate → 会话缓存 gate（与直连相同）；锁内只做纯值提交与释放。
                    lock (rootGate)
                    {
                        if (!slideShowSession.ObserveWindow(stamp, binding, true, replaced, hwnd)) return true;
                        if (replaced)
                        {
                            object oldWindow = (object)pptSlideShowWindow;
                            pptSlideShowWindow = freshWindow;
                            PptComDiagnostics.Transfer((object)pptSlideShowWindow, "root.window");
                            freshWindow = null; // 只在实际安装时转移；同 identity 的临时返回仍在 finally 释放。
                            using (PptPerfTrace.Begin("observe-retired-window-release")) SafeRelease(oldWindow);
                        }
                    }
                    bool changed = observedPage != current || observedTotal != total || observedHwnd != hwnd || replaced ||
                        (current != 0 && (*pptCurrentPage != current || *pptTotalPage != total));
                    observedShow = slideShowSession.Capture();
                    observedPage = current;
                    observedTotal = total;
                    observedHwnd = hwnd;
                    if (current != 0)
                    {
                        *pptCurrentPage = current;
                        *pptTotalPage = total;
                    }
                    else if (replaced || stamp.Session != observedShow.Session || stamp.Lifecycle != "Active")
                        *pptCurrentPage = *pptTotalPage = -1;
                    if (observedShow.Session != stamp.Session) Interlocked.Exchange(ref slideNameCache, string.Empty);
                    Interlocked.Exchange(ref slideShowHwndCache, hwnd);
                    if (catchUpPressId != 0 && slideShowSession.IsCurrent(stamp))
                    {
                        continuousObservedPressId = catchUpPressId;
                        continuousObservedStamp = stamp;
                    }
                    if (changed || current == 0 || total < 0 || stamp.Lifecycle != "Active" || catchUpPressId != 0)
                        RequestPresentationDescriptorRefresh();
                }
                return true;
            }
            catch (Exception error)
            {
                if (IsDisconnectedComObject(error))
                {
                    MarkBindingDisconnected(stamp);
                    return false; // 让 service owner 清理失效 roots，后续重新发现，不能永久保留旧 RCW。
                }
                uint code;
                bool busy = TryGetBusyComErrorCode(error, out code);
                ObserveUnknown(stamp);
                if (busy) presentationDescriptorRetryUtc = DateTime.UtcNow.AddMilliseconds(100);
                ManagedLog.Channel(ManagedLog.LevelWarn, "[PptCOM] show-observation=0 busy=" + (busy ? 1 : 0) +
                    " hr=0x" + (busy ? code : unchecked((uint)ComFailure.ErrorCode(error))).ToString("X8"));
                return true; // 失败只表明 Unknown，不能据此断言用户结束或丢弃可恢复 binding。
            }
            finally
            {
                // Release 也可能等待外部进程，必须与读取耗时分开；原释放顺序不变。
                using (PptPerfTrace.Begin("observe-temporaries-release"))
                {
                    SafeRelease(showPresentation);
                    SafeRelease(freshWindow);
                    SafeRelease(activePresentation);
                }
                perf.Dispose();
            }
        }

        private unsafe void ObserveWithoutView(SlideShowObservationStamp stamp, object presentation,
            object freshWindow, int total)
        {
            // 仍核对窗口与 HWND；同场让路不取 rootGate，以免追在正在翻页的线程后面等待。
            long hwnd;
            using (PptPerfTrace.Begin("observe-hwnd"))
                hwnd = ResolveControlHwnd((object)pptApplication, presentation, freshWindow);
            bool replaced;
            using (PptPerfTrace.Begin("observe-window-identity"))
                replaced = !AreComObjectsEqual((object)pptSlideShowWindow, freshWindow);
            if (!slideShowSession.IsCurrent(stamp)) return;
            if (replaced || (stamp.Window != 0 && hwnd != 0 && hwnd != stamp.Window))
            {
                // 新窗口要等完整观察取得 View 证据后再提交，期间不能沿用旧窗口的页。
                InvalidateContinuousNavigation(false);
                return;
            }
            ContinuousPage sample;
            lock (viewAdmissionGate)
            {
                sample = continuousPage;
                continuousPage = null;
            }
            if (sample == null) return;
            if (total <= 0 || total > 10000 || sample.Index > total)
            {
                using (PptPerfTrace.Begin("continuous-page-stale", sample.Stamp)) { }
                return;
            }

            PresentationDescriptorValue topology = stablePresentationTopology;
            bool hasTopology = hwnd != 0 && sample.SlideId.HasValue && topology != null &&
                topology.bindingRevision == sample.Stamp.Binding &&
                stablePresentationTopologySession == sample.Stamp.Session &&
                topology.totalPage == total && topology.slideIds != null && topology.slideIds.Length == total &&
                topology.slideIds[sample.Index - 1] == sample.SlideId.Value;
            var candidate = hasTopology ? topology.Clone() :
                PresentationDescriptorValue.CreateStatus("Unavailable", sample.Stamp.Binding);
            candidate.currentPage = sample.Index;
            candidate.totalPage = total;
            if (hasTopology)
            {
                candidate.slideShowHwnd = hwnd;
                candidate.currentSlideId = sample.SlideId;
            }
            bool committed = slideShowSession.PublishContinuousPage(sample.Stamp, candidate,
                hasTopology ? "Valid" : "Unknown", () => { *pptCurrentPage = sample.Index; *pptTotalPage = total; },
                // 会话 → 准入（与 WithActiveBinding 同序）：只提交仍在进行或排空中的同一次按压的样本；
                // 已结束的按压由松手后的完整观察接手，避免跨按压发布旧页。
                () => { lock (viewAdmissionGate) return viewAdmission != ViewAdmission.Idle && continuousPressId == sample.PressId; });
            if (committed)
                lock (presentationDescriptorLock) presentationDescriptorCache = candidate;
            using (PptPerfTrace.Begin(committed ? "continuous-page-commit" : "continuous-page-stale", sample.Stamp)) { }
        }

        public unsafe int PptComService()
        {
            ManagedLog.Channel(ManagedLog.LevelInfo, "PPT Monitor ReStarted");
            TraceComState("service.begin", "start");
            lock (viewAdmissionGate) continuousStopping = false;
            slideShowOwner.Start();
            forcePolling = true;
            *pptCurrentPage = *pptTotalPage = -1;
            try
            {
                while (Thread.VolatileRead(ref *offSignal) == 0)
                {
                    ExpireContinuousNavigation();
                    PptComDiagnostics.FlushOfficeEvents();
                    // 先取得最新场次/页面，再让有界命令先于非必要 descriptor，避免旧 stamp 驱动新 Office 状态。
                    // 快速事件只重读绑定对象；ROT 仍保持约 500ms 慢维护，所有 root 都由本 owner 使用。
                    if (Interlocked.Exchange(ref showObservationPending, 0) != 0 &&
                        pptApplication != null && !ObserveBoundShow())
                    { TraceComState("service.stop", "event-observation-ended"); break; }
                    ProcessSlideShowExitRequests();
                    using (PptPerfTrace.Begin("descriptor")) RefreshPresentationDescriptorIfNeeded(false);
                    ProcessSlideShowExitRequests();
                    if (Interlocked.Exchange(ref continuousAnnotationRefreshPending, 0) != 0)
                        RefreshSlideShowAnnotationTool();
                    int wait = slideShowOwner.MaintenanceWaitMilliseconds;
                    if (wait > 0)
                    {
                        slideShowOwner.Wait(OwnerWaitMilliseconds(wait));
                        continue;
                    }
                    try
                    {
                        RetryRetiredEventConnections();
                        using (PptPerfTrace.Begin("maintain-binding")) MaintainBinding();
                        if (pptApplication == null || pptActivePresentation == null)
                        { TraceComState("service.stop", "no-binding"); break; }
                        Interlocked.Exchange(ref showObservationPending, 0);
                        if (!ObserveBoundShow())
                        { TraceComState("service.stop", "maintenance-observation-ended"); break; }
                        ProcessSlideShowExitRequests();
                        using (PptPerfTrace.Begin("descriptor")) RefreshPresentationDescriptorIfNeeded(false);
                        ProcessSlideShowExitRequests();
                        RefreshSlideShowAnnotationTool();
                        ProcessSlideShowExitRequests();
                    }
                    catch (Exception error)
                    {
                        uint code;
                        if (!TryGetBusyComErrorCode(error, out code)) throw;
                        ObserveUnknown(slideShowSession.Capture());
                    }
                    TraceComState("owner.maintenance", "tick");
                    slideShowOwner.MaintenanceCompleted();
                }
            }
            catch (Exception error)
            {
                PptComDiagnostics.CallFailed(0, (object)pptApplication, "service", error);
                ManagedLog.Channel(ManagedLog.LevelError, "[PptCOM] owner-failed hr=0x" + ComFailure.ErrorCode(error).ToString("X8"));
            }
            finally
            {
                using (PptPerfTrace.Begin("shutdown-managed-finally"))
                {
                    TraceComState("service.finally", Thread.VolatileRead(ref *offSignal) == 0 ? "binding-ended" : "off-signal");
                    InvalidateContinuousNavigation(true);
                    using (PptPerfTrace.Begin("shutdown-mailbox-stop")) slideShowOwner.Stop();
                    FullCleanup(true);
                    // 停止只做有界解除重试；外部 COM 持续拒绝时保留 CP/cookie，不假称已释放。
                    using (PptPerfTrace.Begin("shutdown-retired-events"))
                    for (int attempt = 0; attempt < 3 && ComEventRetirementRegistry.PendingCount != 0; ++attempt)
                    {
                        using (PptPerfTrace.Begin("shutdown-retired-event-retry")) RetryRetiredEventConnections();
                        if (ComEventRetirementRegistry.PendingCount != 0 && attempt < 2)
                            using (PptPerfTrace.Begin("shutdown-retired-event-wait")) slideShowOwner.Wait(100);
                    }
                }
            }
            PptComDiagnostics.FlushOfficeEvents();
            TraceComState("service.end", ComEventRetirementRegistry.PendingCount == 0 ? "released" : "pending-events");
            PptComDiagnostics.Summary("service-end");
            return ComEventRetirementRegistry.PendingCount == 0 ? 0 : -1;
        }

        // 信息获取函数
        public string SlideNameIndex()
        {
            return Interlocked.CompareExchange(ref slideNameCache, null, null);
        }
        public IntPtr GetPptHwnd()
        {
            return new IntPtr(Interlocked.Read(ref slideShowHwndCache));
        }
        private int ReadSlideShowAnnotationTool(object view)
        {
            if (view == null) return SlideShowAnnotationToolNone;
            try
            {
                if (Convert.ToBoolean(ReadScalar(view, "LaserPointerEnabled"), CultureInfo.InvariantCulture))
                    return SlideShowAnnotationToolLaser;
            }
            catch { }
            object pointerTypeValue;
            try { pointerTypeValue = ReadScalar(view, "PointerType"); }
            catch { return SlideShowAnnotationToolNone; }
            if (HasSlideShowPointerName(pointerTypeValue, "ppSlideShowPointerHighlighter", "Highlighter"))
                return SlideShowAnnotationToolHighlighter;
            if (HasSlideShowPointerName(pointerTypeValue, "ppSlideShowPointerPen") ||
                CoerceToInt(pointerTypeValue, SlideShowPointerNone) == SlideShowPointerPen)
                return SlideShowAnnotationToolPen;
            return SlideShowAnnotationToolNone;
        }
        private void RefreshSlideShowAnnotationTool()
        {
            SlideShowObservationStamp stamp = slideShowSession.Capture();
            long unused;
            if (!TryEnterOwnerView(out unused))
            {
                using (PptPerfTrace.Begin("annotation-yield", stamp)) { }
                return;
            }
            int tool = SlideShowAnnotationToolNone;
            object view = null;
            PptPerfSpan perf = PptPerfTrace.Begin("annotation", stamp);
            try
            {
                if (stamp.Lifecycle == "Active" && stamp.Session > 0 && pptSlideShowWindow != null)
                {
                    view = presentationAccessor.GetProperty((object)pptSlideShowWindow, "View");
                    tool = ReadSlideShowAnnotationTool(view);
                }
            }
            catch { }
            finally
            {
                try { SafeRelease(view); perf.Dispose(); }
                finally { ExitOwnerView(); }
            }
            SlideShowObservationStamp current = slideShowSession.Capture();
            if (current.Session != stamp.Session || current.Binding != stamp.Binding ||
                current.Window != stamp.Window || current.Lifecycle != stamp.Lifecycle) return;
            lock (annotationToolLock)
            {
                annotationToolSession = stamp.Session;
                annotationToolBinding = stamp.Binding;
                annotationToolWindow = stamp.Window;
                annotationToolCache = tool;
            }
        }
        public int GetSlideShowAnnotationTool()
        {
            // native 轮询只读 owner 发布的纯值，不跨线程访问 Office RCW。
            SlideShowObservationStamp stamp = slideShowSession.Capture();
            lock (annotationToolLock)
                return stamp.Lifecycle == "Active" && stamp.Session > 0 &&
                    stamp.Session == annotationToolSession && stamp.Binding == annotationToolBinding &&
                    stamp.Window == annotationToolWindow ? annotationToolCache : SlideShowAnnotationToolNone;
        }
        public bool ExitSlideShowAnnotationTool()
        {
            SlideShowObservationStamp stamp = slideShowSession.Capture();
            return stamp.Lifecycle == "Active" && stamp.Session > 0 &&
                RequestOwnerCommand(stamp, SlideShowOwnerOperation.ExitAnnotation, false) == 1;
        }
        private bool ResetSlideShowPointer(object view)
        {
            // 枚举是写入值，不是类型接口依赖；dynamic 对 Office 枚举和 WPS 整数均按 IDispatch 传递。
            try { presentationAccessor.SetProperty(view, "PointerType", PpSlideShowPointerType.ppSlideShowPointerAutoArrow); return true; }
            catch { return false; }
        }
        private bool DisableSlideShowLaser(object view)
        {
            try { presentationAccessor.SetProperty(view, "LaserPointerEnabled", false); return true; }
            catch { return false; }
        }
        private int ExitSlideShowAnnotationToolOnOwner(SlideShowExitRequest request)
        {
            if (request.IsCancelled || !slideShowSession.Matches(request.Session) ||
                pptSlideShowWindow == null) return 0;
            SlideShowObservationStamp stamp = slideShowSession.Capture();
            object view = null;
            try
            {
                view = presentationAccessor.GetProperty((object)pptSlideShowWindow, "View");
                if (request.IsCancelled || !slideShowSession.IsCurrent(stamp) ||
                    !slideShowSession.Matches(request.Session)) return 0;
                int tool = ReadSlideShowAnnotationTool(view);
                if (tool == SlideShowAnnotationToolNone) return 0;
                if (tool == SlideShowAnnotationToolLaser && !DisableSlideShowLaser(view)) return -1;
                bool pointerReset = ResetSlideShowPointer(view);
                if (!pointerReset && tool != SlideShowAnnotationToolLaser) return -1;
                if (ReadSlideShowAnnotationTool(view) != SlideShowAnnotationToolNone) return -1;
                lock (annotationToolLock)
                {
                    if (annotationToolSession == stamp.Session && annotationToolWindow == stamp.Window)
                        annotationToolCache = SlideShowAnnotationToolNone;
                }
                return 1;
            }
            catch { return -1; }
            finally { SafeRelease(view); }
        }
        private IntPtr GetPptHwndFromSlideShowWindow(object window)
        {
            try
            {
                object value = ReadScalar(window, "HWND");
                return value is IntPtr ? (IntPtr)value : new IntPtr(Convert.ToInt64(value, CultureInfo.InvariantCulture));
            }
            catch { return IntPtr.Zero; }
        }

        private long ResolveControlHwnd(object application, object presentation, object window)
        {
            // 句柄忙碌时只撤掉窗口能力；描述符仍按 busy 重试，退出继续定向到本场 COM 窗口。
            try { return ResolveSlideShowHwnd(application, presentation, window); }
            catch (Exception error)
            {
                uint code;
                if (IsDisconnectedComObject(error) || !TryGetBusyComErrorCode(error, out code)) throw;
                return 0;
            }
        }

        private long ResolveSlideShowHwnd(object application, object presentation, object window)
        {
            // 仅复测取不到放映窗口的提供方；文稿、页码和命令不受影响。
            if (Environment.GetEnvironmentVariable("INKEYS_PPT_FORCE_WINDOWLESS") == "1") return 0;
            long direct = 0;
            try
            {
                object value = ReadScalar(window, "HWND");
                direct = value is IntPtr ? ((IntPtr)value).ToInt64() : Convert.ToInt64(value, CultureInfo.InvariantCulture);
            }
            catch (Exception error)
            {
                uint code;
                if (IsDisconnectedComObject(error) || TryGetBusyComErrorCode(error, out code)) throw;
            }
            if (direct != 0)
                return !Marshal.IsComObject(window) || IsWindow(new IntPtr(direct)) ? direct : 0;
            if (!Marshal.IsComObject(application)) return 0;

            object showPresentation = null;
            try
            {
                // HWND 是已验证的受限标量例外；Application.HWND 只给出进程锚，绝不直接当放映句柄。
                var typedApplication = application as Microsoft.Office.Interop.PowerPoint.Application;
                // 兼容仅提供晚绑定 HWND 的应用。应用窗口只用于确定进程，仍须核实放映窗口和文稿。
                IntPtr applicationWindow = typedApplication != null ? new IntPtr(typedApplication.HWND) :
                    GetPptHwndFromSlideShowWindow(application);
                if (!IsWindow(applicationWindow)) return 0;
                uint processId;
                GetWindowThreadProcessId(applicationWindow, out processId);
                if (processId == 0 || GetSlideShowWindowsCount(application) != 1) return 0;
                showPresentation = presentationAccessor.GetProperty(window, "Presentation");
                if (!AreComObjectsEqual(showPresentation, presentation)) return 0;
                string fullName = Convert.ToString(ReadScalar(presentation, "FullName"), CultureInfo.InvariantCulture);
                return GetPptHwndWin32(fullName, processId).ToInt64();
            }
            catch (Exception error)
            {
                uint code;
                if (IsDisconnectedComObject(error) || TryGetBusyComErrorCode(error, out code)) throw;
                return 0;
            }
            finally { SafeRelease(showPresentation); }
        }

        private IntPtr GetPptHwndWin32(string presFullName, uint processId)
        {
            try
            {
                string fileName = Path.GetFileName(presFullName);
                if (processId == 0 || string.IsNullOrWhiteSpace(fileName)) return IntPtr.Zero;
                // 不按应用名称筛选。只接受进程、文稿与放映窗口类都能对应的唯一候选。
                List<SlideShowWindowEvidence> candidates = new List<SlideShowWindowEvidence>();
                EnumWindows((hwnd, parameter) =>
                {
                    uint actualProcessId;
                    GetWindowThreadProcessId(hwnd, out actualProcessId);
                    if (actualProcessId != processId || !IsWindowVisible(hwnd)) return true;
                    StringBuilder className = new StringBuilder(256);
                    GetClassName(hwnd, className, className.Capacity);
                    StringBuilder title = new StringBuilder(GetWindowTextLength(hwnd) + 1);
                    GetWindowText(hwnd, title, title.Capacity);
                    candidates.Add(new SlideShowWindowEvidence { Handle = hwnd, ProcessId = actualProcessId,
                        ClassName = className.ToString(), Title = title.ToString() });
                    return true;
                }, IntPtr.Zero);
                IntPtr result = SlideShowWindowEvidence.Select(candidates, processId, fileName);
                uint finalProcessId;
                if (result == IntPtr.Zero || !IsWindow(result) ||
                    GetWindowThreadProcessId(result, out finalProcessId) == 0 || finalProcessId != processId)
                    return IntPtr.Zero;
                StringBuilder finalClass = new StringBuilder(256);
                GetClassName(result, finalClass, finalClass.Capacity);
                StringBuilder finalTitle = new StringBuilder(GetWindowTextLength(result) + 1);
                GetWindowText(result, finalTitle, finalTitle.Capacity);
                if (!string.Equals(finalClass.ToString(), "screenClass", StringComparison.OrdinalIgnoreCase) ||
                    finalTitle.ToString().IndexOf(fileName, StringComparison.OrdinalIgnoreCase) < 0)
                    return IntPtr.Zero;
                return result;
            }
            catch { return IntPtr.Zero; }
        }

        private int GetCurrentSlideIndexFromView(object view, int? viewState)
        {
            object slide = null;
            try
            {
                try
                {
                    using (PptPerfTrace.Begin("read-current-slide-get"))
                        slide = presentationAccessor.GetProperty(view, "Slide");
                }
                catch (COMException error)
                {
                    if (!IsUnavailableShowSlide(error, viewState)) throw;
                    return -1;
                }
                using (PptPerfTrace.Begin("read-current-slide-index"))
                    return Convert.ToInt32(ReadScalar(slide, "SlideIndex"), CultureInfo.InvariantCulture);
            }
            finally { using (PptPerfTrace.Begin("read-current-slide-release")) SafeRelease(slide); }
        }
        private int GetTotalSlideIndex(object presentation)
        {
            object slides = null;
            try
            {
                using (PptPerfTrace.Begin("read-slides-get"))
                    slides = presentationAccessor.GetProperty(presentation, "Slides");
                using (PptPerfTrace.Begin("read-slides-count"))
                    return Convert.ToInt32(ReadScalar(slides, "Count"), CultureInfo.InvariantCulture);
            }
            finally { using (PptPerfTrace.Begin("read-slides-release")) SafeRelease(slides); }
        }
        private int GetSlideShowWindowsCount(object application)
        {
            object windows = null;
            try
            {
                using (PptPerfTrace.Begin("read-show-windows-get"))
                    windows = presentationAccessor.GetProperty(application, "SlideShowWindows");
                using (PptPerfTrace.Begin("read-show-windows-count"))
                    return Convert.ToInt32(ReadScalar(windows, "Count"), CultureInfo.InvariantCulture);
            }
            finally { using (PptPerfTrace.Begin("read-show-windows-release")) SafeRelease(windows); }
        }

        private int GetPresentationsCount(object application)
        {
            object presentations = null;
            try
            {
                using (PptPerfTrace.Begin("read-presentations-get"))
                    presentations = presentationAccessor.GetProperty(application, "Presentations");
                using (PptPerfTrace.Begin("read-presentations-count"))
                    return Convert.ToInt32(ReadScalar(presentations, "Count"), CultureInfo.InvariantCulture);
            }
            finally { using (PptPerfTrace.Begin("read-presentations-release")) SafeRelease(presentations); }
        }

        private int RequestOwnerCommand(SlideShowObservationStamp stamp,
            SlideShowOwnerOperation operation, bool check)
        {
            long id = Interlocked.Increment(ref pptOwnerDiagnosticSequence);
            PptPerfSpan perf = PptPerfTrace.Begin("managed-request", operation, id, stamp);
            int result = -2;
            SlideShowExitRequest request = null;
            try
            {
                if (!slideShowSession.Matches(stamp.Session)) return result = 0;
                request = new SlideShowExitRequest(stamp, operation, check);
                request.DiagnosticId = id;
                TracePptOwnerDiagnostic("enqueue id=" + request.DiagnosticId.ToString(CultureInfo.InvariantCulture) +
                    " session=" + stamp.Session.ToString(CultureInfo.InvariantCulture) +
                    " operation=" + operation);
                if (slideShowOwner.IsOwner)
                {
                    if (!TryEnterOwnerCommand())
                        return result = slideShowOwner.Enqueue(request) ? 0 : -1;
                    try { return result = request.TryBeginExecution() ? ExecuteOwnerCommand(request) : 0; }
                    finally { ExitOwnerCommand(); }
                }
                PptPerfSpan wait = PptPerfTrace.Begin("mailbox-wait", request);
                try { result = slideShowOwner.Request(request, 2000); }
                finally
                {
                    wait.SetResult(result);
                    wait.SetRequestState(request);
                    wait.Dispose();
                }
                if (result == -1)
                    TracePptOwnerDiagnostic((request.IsCompleted ? "wait-failed" : "timeout") +
                        " id=" + request.DiagnosticId.ToString(CultureInfo.InvariantCulture) +
                        " session=" + stamp.Session.ToString(CultureInfo.InvariantCulture) +
                        " operation=" + operation + " executing=" + (request.HasStarted ? 1 : 0));
                return result;
            }
            finally
            {
                perf.SetResult(result);
                if (request != null) perf.SetRequestState(request);
                perf.Dispose();
            }
        }

        private int ExecuteOwnerCommand(SlideShowExitRequest request)
        {
            long started = Stopwatch.GetTimestamp();
            TracePptOwnerDiagnostic("start id=" + request.DiagnosticId.ToString(CultureInfo.InvariantCulture) +
                " session=" + request.Session.ToString(CultureInfo.InvariantCulture) +
                " operation=" + request.Operation);
            PptPerfSpan perf = PptPerfTrace.Begin("owner", request);
            int result = -1;
            try
            {
                result = ExecuteOwnerCommandCore(request);
                return result;
            }
            finally
            {
                TracePptOwnerDiagnostic("complete id=" + request.DiagnosticId.ToString(CultureInfo.InvariantCulture) +
                    " session=" + request.Session.ToString(CultureInfo.InvariantCulture) +
                    " operation=" + request.Operation + " result=" + result.ToString(CultureInfo.InvariantCulture) +
                    " ms=" + DiagnosticMilliseconds(started).ToString("F3", CultureInfo.InvariantCulture));
                perf.SetResult(result);
                perf.SetRequestState(request);
                perf.Dispose();
            }
        }

        private int ExecuteOwnerCommandCore(SlideShowExitRequest request)
        {
            if (request.IsCancelled || !slideShowSession.Matches(request.Session) ||
                (request.HasStamp && !slideShowSession.IsCurrent(request.Stamp))) return 0;
            object window = (object)pptSlideShowWindow;
            SlideShowObservationStamp stamp = slideShowSession.Capture();
            if (window == null) return 0;
            if (request.Operation == SlideShowOwnerOperation.ExitAnnotation)
                return ExitSlideShowAnnotationToolOnOwner(request);
            if (request.Operation == SlideShowOwnerOperation.ExitShow)
                return SlideShowSessionExit.Execute(request, slideShowSession, window, presentationAccessor,
                    captured => ResolveControlHwnd((object)pptApplication, (object)pptActivePresentation, captured));
            // 翻页已改为调用线程直连（NavigateSlideShow），不应再进入 owner 邮箱。
            if (request.Operation == SlideShowOwnerOperation.Next ||
                request.Operation == SlideShowOwnerOperation.Previous) return 0;
            object temporary = null;
            try
            {
                if (request.Operation == SlideShowOwnerOperation.Activate)
                {
                    if (!slideShowSession.IsCurrent(stamp)) return 0;
                    presentationAccessor.InvokeMethod(window, "Activate");
                    return 1;
                }
                using (PptPerfTrace.Begin("view-get"))
                temporary = presentationAccessor.GetProperty(window, "SlideNavigation");
                if (!slideShowSession.IsCurrent(stamp) || !slideShowSession.Matches(request.Session)) return 0;
                presentationAccessor.SetProperty(temporary, "Visible", true);
                Interlocked.Exchange(ref showObservationPending, 1);
                RequestPresentationDescriptorRefresh();
                return 1;
            }
            catch { return -1; }
            finally { SafeRelease(temporary); }
        }

        public int NavigateIfSession(long showSessionRevision, long bindingRevision, bool next)
        {
            var stamp = slideShowSession.Capture();
            if (stamp.Session != showSessionRevision || stamp.Binding != bindingRevision || bindingRevision <= 0)
                return 0;
            // 复用直连路径，在 rootGate 内复核原场次后才借用窗口。
            return NavigateSlideShowCore(next ? SlideShowOwnerOperation.Next : SlideShowOwnerOperation.Previous,
                stamp, 0, false);
        }

        // 翻页直连：在调用线程上直接对 owner 持有的放映窗口取 View 并翻页，不进 owner 邮箱、
        // 不等 owner 手里的观察或维护（Office 播动画时每次往返都很慢，排队会让翻页赶不上打断动画）。
        // 返回 1=已调用 Office；0=场次不匹配或无放映窗口，未调用；-1=Office 调用抛异常（不重试）。
        private int NavigateSlideShow(SlideShowOwnerOperation operation)
        {
            return NavigateSlideShowCore(operation, slideShowSession.Capture(), 0, false);
        }

        public int NavigateContinuous(long showSessionRevision, long bindingRevision, long pressId, bool next, bool readPage)
        {
            if (pressId <= 0 || !slideShowSession.WithActiveBinding(showSessionRevision, bindingRevision, () =>
            {
                lock (viewAdmissionGate)
                {
                    if (!IsActivePressLocked(showSessionRevision, bindingRevision, pressId) ||
                        ownerViewInFlight != 0) return false;
                    ++navigationInFlight;
                    continuousActivity = Stopwatch.GetTimestamp();
                    return true;
                }
            })) return 0;
            try
            {
                return NavigateSlideShowCore(next ? SlideShowOwnerOperation.Next : SlideShowOwnerOperation.Previous,
                    new SlideShowObservationStamp { Session = showSessionRevision, Binding = bindingRevision },
                    pressId, readPage);
            }
            finally
            {
                // 最后一笔在途导航释放 View 之后，才允许 owner 再进 View。
                lock (viewAdmissionGate)
                {
                    --navigationInFlight;
                    continuousActivity = Stopwatch.GetTimestamp();
                    FinishContinuousDrainLocked();
                    Monitor.PulseAll(viewAdmissionGate);
                }
            }
        }

        private bool CanAdvanceContinuous(object view)
        {
            // 结束页可能没有 2013，隐藏尾页也不能按总数推断。每次长按前进前须能确认仍在真实页。
            try
            {
                int? state = null;
                try { state = ParseShowState(ReadScalar(view, "State")); }
                catch (Exception error) { if (!IsMissingComMember(error)) throw; }
                return state != 5 && GetCurrentSlideIndexFromView(view, state) > 0;
            }
            catch { return false; } // 读页暂不可用时停下本次长按，交回 owner 核验。
        }

        private void ReadContinuousPage(object view, SlideShowObservationStamp before, long pressId, bool readPage)
        {
            SlideShowObservationStamp stamp = slideShowSession.Capture();
            if (stamp.Session != before.Session || stamp.Binding != before.Binding ||
                stamp.Lifecycle != "Active") return;
            // 实测 2013 在 Next 返回后约 0.3 ms 才到、返回时 Slide 已是新页：事件可信时与上次读页的序号比较，
            // 跨页后的下一步就会读；不可信（轮询）时由原生按 300 ms 节奏给出 readPage。
            lock (viewAdmissionGate)
            {
                if (!IsActivePressLocked(stamp.Session, stamp.Binding, pressId)) return;
                bool read = stamp.PageEventsTrusted ? stamp.PageChangeSequence != continuousReadSequence : readPage;
                if (!read) return;
            }

            object slide = null;
            var sample = new ContinuousPage { Stamp = stamp, PressId = pressId };
            using (PptPerfTrace.Begin("continuous-page-read", stamp))
            try
            {
                slide = presentationAccessor.GetProperty(view, "Slide");
                sample.Index = Convert.ToInt32(ReadScalar(slide, "SlideIndex"), CultureInfo.InvariantCulture);
                if (sample.Index <= 0) return;
                try
                {
                    int id = Convert.ToInt32(ReadScalar(slide, "SlideID"), CultureInfo.InvariantCulture);
                    if (id > 0) sample.SlideId = id;
                }
                catch { }
            }
            catch { return; } // 结束屏等情况读不到 Slide，交由松手后的完整观察处理。
            finally { SafeRelease(slide); }

            lock (viewAdmissionGate)
            {
                if (!IsActivePressLocked(stamp.Session, stamp.Binding, pressId)) return;
                continuousPage = sample;
                // 取得有效页码后才记下读前序号：读失败时下一拍重试，读页期间新到的 2013 也会保留。
                continuousReadSequence = stamp.PageChangeSequence;
            }
        }

        private int NavigateSlideShowCore(SlideShowOwnerOperation operation,
            SlideShowObservationStamp stamp, long pressId, bool readPage)
        {
            long id = Interlocked.Increment(ref pptOwnerDiagnosticSequence);
            long started = Stopwatch.GetTimestamp();
            PptPerfSpan perf = PptPerfTrace.Begin("managed-request", operation, id, stamp);
            int result = 0;
            try
            {
                if (!slideShowSession.Matches(stamp.Session)) return result = 0;
                // 持 rootGate 借用放映窗口 root；owner 替换/释放该 root 时会等这里结束。
                lock (rootGate)
                {
                    // owner 先推进场次再持锁换窗：锁内复核场次，避免旧按下落到刚装入的新场次窗口。
                    if (pressId == 0)
                    {
                        if (!slideShowSession.Matches(stamp.Session)) return result = 0;
                    }
                    else if (!slideShowSession.WithActiveBinding(stamp.Session, stamp.Binding, () =>
                    {
                        lock (viewAdmissionGate) return IsActivePressLocked(stamp.Session, stamp.Binding, pressId);
                    })) return result = 0;
                    object window = (object)pptSlideShowWindow;
                    if (window == null) return result = 0;
                    object view = null;
                    try
                    {
                        // View 是本次独立取得的临时对象，必须在 finally 中恰好释放一次；禁止链式 window.View.Next()。
                        using (PptPerfTrace.Begin("view-get"))
                            view = presentationAccessor.GetProperty(window, "View");
                        if (pressId != 0 && operation == SlideShowOwnerOperation.Next)
                        {
                            if (!CanAdvanceContinuous(view))
                            {
                                EndContinuousNavigation(pressId);
                                return result = 0;
                            }
                            // 读页期间可能松手或换场，在真正调用 Next 前再核对一次。
                            if (!slideShowSession.WithActiveBinding(stamp.Session, stamp.Binding, () =>
                            {
                                lock (viewAdmissionGate) return IsActivePressLocked(stamp.Session, stamp.Binding, pressId);
                            })) return result = 0;
                        }
                        // 以实际 Invoke 为边界，同步事件只在本次调用推进序号时触发读页。
                        SlideShowObservationStamp before = pressId != 0 ? slideShowSession.Capture() : stamp;
                        using (PptPerfTrace.Begin("invoke"))
                            presentationAccessor.InvokeMethod(view,
                                operation == SlideShowOwnerOperation.Next ? "Next" : "Previous");
                        result = 1;
                        if (pressId != 0) ReadContinuousPage(view, before, pressId, readPage);
                    }
                    catch { result = -1; }
                    finally { SafeRelease(view); }
                }
                return result;
            }
            finally
            {
                perf.SetResult(result);
                perf.Dispose();
                TracePptOwnerDiagnostic("direct id=" + id.ToString(CultureInfo.InvariantCulture) +
                    " session=" + stamp.Session.ToString(CultureInfo.InvariantCulture) +
                    " operation=" + operation + " result=" + result.ToString(CultureInfo.InvariantCulture) +
                    " ms=" + DiagnosticMilliseconds(started).ToString("F3", CultureInfo.InvariantCulture));
                // 锁外只写纯值并唤醒 owner：随后照常观察并发布新页。
                if (result == 1)
                {
                    Interlocked.Exchange(ref showObservationPending, 1);
                    RequestPresentationDescriptorRefresh();
                }
            }
        }

        // check 仅为保持 COM 方法签名而保留：结束放映页可绘制，不再拦截翻过结束页。
        public void NextSlideShow(bool check)
        { NavigateSlideShow(SlideShowOwnerOperation.Next); }
        public void PreviousSlideShow()
        { NavigateSlideShow(SlideShowOwnerOperation.Previous); }
        public void EndSlideShow()
        { RequestOwnerCommand(slideShowSession.Capture(), SlideShowOwnerOperation.ExitShow, false); }
        public void ViewSlideShow()
        { RequestOwnerCommand(slideShowSession.Capture(), SlideShowOwnerOperation.View, false); }
        public void ActivateSildeShowWindow()
        { RequestOwnerCommand(slideShowSession.Capture(), SlideShowOwnerOperation.Activate, false); }

        // 外部引用函数
        private delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

        [DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);
        [DllImport("user32.dll")]
        private static extern IntPtr GetForegroundWindow();
        [DllImport("ole32.dll")]
        private static extern int GetRunningObjectTable(int reserved, out IRunningObjectTable prot);
        [DllImport("ole32.dll")]
        private static extern int CreateBindCtx(int reserved, out IBindCtx ppbc);
        [DllImport("ole32.dll", CharSet = CharSet.Unicode)]
        private static extern int CLSIDFromProgID(string lpszProgID, out Guid pclsid);
        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool EnumWindows(EnumWindowsProc lpEnumFunc, IntPtr lParam);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetWindowText(IntPtr hWnd, StringBuilder lpString, int nMaxCount);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetWindowTextLength(IntPtr hWnd);
        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool IsWindowVisible(IntPtr hWnd);
        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool IsWindow(IntPtr hWnd);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetClassName(IntPtr hWnd, StringBuilder className, int maximum);

    }
}

// 未完善列表
/*
public int GetSlideShowViewAdvanceMode()
{
    int AdvanceMode = -1;

    try
    {
        if (pptActivePresentation.SlideShowSettings.AdvanceMode == PpSlideShowAdvanceMode.ppSlideShowUseSlideTimings) AdvanceMode = 1;
        else AdvanceMode = 0;
    }
    catch
    {
    }

    return AdvanceMode;
}

public int SetSlideShowViewAdvanceMode(int AdvanceMode)
{
    try
    {
        if (AdvanceMode == 1) pptActivePresentation.SlideShowSettings.AdvanceMode = PpSlideShowAdvanceMode.ppSlideShowUseSlideTimings;
    }
    catch
    {
    }

    return AdvanceMode;
}
*/
