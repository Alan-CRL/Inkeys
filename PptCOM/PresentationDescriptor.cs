using System;
using System.Collections.Generic;
using System.Globalization;
using System.Diagnostics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Web.Script.Serialization;

namespace PptCOM
{
    internal sealed class PresentationDescriptorValue
    {
        public int schemaVersion { get; set; }
        public string provider { get; set; }
        public string status { get; set; }
        public string fullName { get; set; }
        public string presentationName { get; set; }
        public int applicationProcessId { get; set; }
        public long slideShowHwnd { get; set; }
        public int currentPage { get; set; }
        public int totalPage { get; set; }
        public int? currentSlideId { get; set; }
        public int[] slideIds { get; set; }
        public long bindingRevision { get; set; }

        public PresentationDescriptorValue Clone()
        {
            return new PresentationDescriptorValue
            {
                schemaVersion = schemaVersion,
                provider = provider,
                status = status,
                fullName = fullName,
                presentationName = presentationName,
                applicationProcessId = applicationProcessId,
                slideShowHwnd = slideShowHwnd,
                currentPage = currentPage,
                totalPage = totalPage,
                currentSlideId = currentSlideId,
                slideIds = slideIds == null ? new int[0] : (int[])slideIds.Clone(),
                bindingRevision = bindingRevision
            };
        }

        public static PresentationDescriptorValue CreateStatus(
            string status, long bindingRevision)
        {
            return new PresentationDescriptorValue
            {
                schemaVersion = 1,
                provider = "Unknown",
                status = status,
                fullName = string.Empty,
                presentationName = string.Empty,
                slideIds = new int[0],
                bindingRevision = bindingRevision
            };
        }
    }

    internal interface ILateBoundComAccessor
    {
        object GetProperty(object target, string name);
        object GetItem(object collection, int oneBasedIndex);
        void SetProperty(object target, string name, object value);
        void InvokeMethod(object target, string name);
        bool IsComObject(object value);
        void Release(object value);
    }

    internal sealed class MarshalLateBoundComAccessor : ILateBoundComAccessor
    {
        private readonly Func<object, int?> typedSlideShowHwnd;

        public MarshalLateBoundComAccessor() : this(ReadTypedSlideShowHwnd) { }

        internal MarshalLateBoundComAccessor(Func<object, int?> typedSlideShowHwnd)
        {
            if (typedSlideShowHwnd == null) throw new ArgumentNullException("typedSlideShowHwnd");
            this.typedSlideShowHwnd = typedSlideShowHwnd;
        }

        private static int? ReadTypedSlideShowHwnd(object target)
        {
            // PowerPoint 的 HWND 可由类型接口读取，但不一定暴露给 IDispatch；借用根对象，不释放 RCW。
            var window = target as Microsoft.Office.Interop.PowerPoint.SlideShowWindow;
            return window == null ? (int?)null : window.HWND;
        }

        private static object Invoke(object target, string name,
            BindingFlags flags, object[] arguments)
        {
            if (target == null) throw new ArgumentNullException("target");
            try
            {
                return target.GetType().InvokeMember(name,
                    flags | BindingFlags.Public | BindingFlags.Instance |
                    BindingFlags.OptionalParamBinding, null, target, arguments,
                    CultureInfo.InvariantCulture);
            }
            catch (TargetInvocationException exception)
            {
                throw exception.InnerException ?? exception;
            }
        }

        public object GetProperty(object target, string name)
        {
            if (!PptComDiagnostics.Enabled) return GetPropertyCore(target, name);
            string member = "get:" + name;
            long call = PptComDiagnostics.BeginCall(target, member);
            long started = Stopwatch.GetTimestamp();
            try
            {
                object result = GetPropertyCore(target, name);
                long elapsed = Stopwatch.GetTimestamp() - started;
                return PptComDiagnostics.Returned(call, target, member, result, elapsed);
            }
            catch (Exception error) { PptComDiagnostics.CallFailed(call, target, member, error, Stopwatch.GetTimestamp() - started); throw; }
        }

        private object GetPropertyCore(object target, string name)
        {
            if (target == null) throw new ArgumentNullException("target");
            if (name == "HWND")
            {
                int? hwnd = typedSlideShowHwnd(target);
                if (hwnd.HasValue) return hwnd.Value;
            }
            // HWND 已证实受限，非 PIA 提供方只在此标量允许反射；busy 不重复调用。
            if (name == "HWND") return Invoke(target, name, BindingFlags.GetProperty, null);
            // 字符串只是测试边界，生产逐成员使用真正的 dynamic，不回退到反射。
            dynamic value = target;
            switch (name)
            {
                case "Application": return value.Application;
                case "ActivePresentation": return value.ActivePresentation;
                case "Presentation": return value.Presentation;
                case "SlideShowWindow": return value.SlideShowWindow;
                case "SlideShowWindows": return value.SlideShowWindows;
                case "Presentations": return value.Presentations;
                case "Name": return value.Name;
                case "Caption": return value.Caption;
                case "FullName": return value.FullName;
                case "View": return value.View;
                case "State": return value.State;
                case "Slide": return value.Slide;
                case "Slides": return value.Slides;
                case "Count": return value.Count;
                case "SlideIndex": return value.SlideIndex;
                case "SlideID": return value.SlideID;
                case "Active": return value.Active;
                case "SlideNavigation": return value.SlideNavigation;
                case "PointerType": return value.PointerType;
                case "LaserPointerEnabled": return value.LaserPointerEnabled;
                default: throw new MissingMemberException(name);
            }
        }

        public object GetItem(object collection, int oneBasedIndex)
        {
            if (!PptComDiagnostics.Enabled) return ((dynamic)collection).Item(oneBasedIndex);
            long call = PptComDiagnostics.BeginCall(collection, "Item");
            long started = Stopwatch.GetTimestamp();
            try
            {
                object result = ((dynamic)collection).Item(oneBasedIndex);
                long elapsed = Stopwatch.GetTimestamp() - started;
                return PptComDiagnostics.Returned(call, collection, "Item", result, elapsed);
            }
            catch (Exception error) { PptComDiagnostics.CallFailed(call, collection, "Item", error, Stopwatch.GetTimestamp() - started); throw; }
        }

        public void SetProperty(object target, string name, object value)
        {
            if (!PptComDiagnostics.Enabled) { SetPropertyCore(target, name, value); return; }
            string member = "set:" + name;
            long call = PptComDiagnostics.BeginCall(target, member);
            long started = Stopwatch.GetTimestamp();
            try
            {
                SetPropertyCore(target, name, value);
                long elapsed = Stopwatch.GetTimestamp() - started;
                PptComDiagnostics.Returned(call, target, member, null, elapsed);
            }
            catch (Exception error) { PptComDiagnostics.CallFailed(call, target, member, error, Stopwatch.GetTimestamp() - started); throw; }
        }

        private void SetPropertyCore(object target, string name, object value)
        {
            dynamic instance = target;
            switch (name)
            {
                case "Visible": instance.Visible = Convert.ToBoolean(value, CultureInfo.InvariantCulture); break;
                case "LaserPointerEnabled": instance.LaserPointerEnabled = Convert.ToBoolean(value, CultureInfo.InvariantCulture); break;
                case "PointerType":
                    instance.PointerType = (Microsoft.Office.Interop.PowerPoint.PpSlideShowPointerType)
                        Convert.ToInt32(value, CultureInfo.InvariantCulture); break;
                default: throw new MissingMemberException(name);
            }
        }

        public void InvokeMethod(object target, string name)
        {
            if (!PptComDiagnostics.Enabled) { InvokeMethodCore(target, name); return; }
            long call = PptComDiagnostics.BeginCall(target, name);
            long started = Stopwatch.GetTimestamp();
            try
            {
                InvokeMethodCore(target, name);
                long elapsed = Stopwatch.GetTimestamp() - started;
                PptComDiagnostics.Returned(call, target, name, null, elapsed);
            }
            catch (Exception error) { PptComDiagnostics.CallFailed(call, target, name, error, Stopwatch.GetTimestamp() - started); throw; }
        }

        private void InvokeMethodCore(object target, string name)
        {
            dynamic value = target;
            switch (name)
            {
                case "Exit": value.Exit(); break;
                case "Next": value.Next(); break;
                case "Previous": value.Previous(); break;
                case "Activate": value.Activate(); break;
                default: throw new MissingMemberException(name);
            }
        }

        public bool IsComObject(object value)
        {
            return value != null && Marshal.IsComObject(value);
        }

        public void Release(object value)
        {
            if (!IsComObject(value)) return;
            try
            {
                PptComDiagnostics.Release(value, "accessor");
            }
            catch
            {
            }
        }
    }

    internal sealed class PresentationDescriptorReader
    {
        private const int MaximumIdentityUtf8Bytes = 32768;
        private const int MaximumSlides = 10000;
        private readonly ILateBoundComAccessor accessor;
        private readonly Func<IntPtr, int> processIdResolver;
        private readonly Func<object, object, object, long> windowResolver;

        public PresentationDescriptorReader(ILateBoundComAccessor accessor,
            Func<IntPtr, int> processIdResolver)
            : this(accessor, processIdResolver, null) { }

        public PresentationDescriptorReader(ILateBoundComAccessor accessor,
            Func<IntPtr, int> processIdResolver,
            Func<object, object, object, long> windowResolver)
        {
            if (accessor == null) throw new ArgumentNullException("accessor");
            this.accessor = accessor;
            this.processIdResolver = processIdResolver;
            this.windowResolver = windowResolver;
        }

        private static bool IsBusy(Exception exception)
        {
            Exception current = exception;
            while (current != null)
            {
                COMException com = current as COMException;
                if (com != null)
                {
                    uint code = unchecked((uint)com.ErrorCode);
                    if (code == 0x8001010A || code == 0x800AC472 ||
                        code == 0x80010001) return true;
                }
                current = current.InnerException;
            }
            return false;
        }

        private object GetScalar(object target, string name)
        {
            object value = null;
            try
            {
                value = accessor.GetProperty(target, name);
                if (accessor.IsComObject(value))
                    throw new InvalidCastException(name + " returned a COM object");
                return value;
            }
            finally
            {
                if (accessor.IsComObject(value)) accessor.Release(value);
            }
        }

        private int GetInt32(object target, string name)
        {
            return Convert.ToInt32(GetScalar(target, name),
                CultureInfo.InvariantCulture);
        }

        private long GetInt64(object target, string name)
        {
            object value = GetScalar(target, name);
            if (value is IntPtr) return ((IntPtr)value).ToInt64();
            return Convert.ToInt64(value, CultureInfo.InvariantCulture);
        }

        private string TryGetString(object target, string name)
        {
            try
            {
                object value = GetScalar(target, name);
                string result = Convert.ToString(value,
                    CultureInfo.InvariantCulture) ?? string.Empty;
                // 损坏的 IDispatch 也不能让 owner 缓存或序列化无界身份字符串。
                if (Encoding.UTF8.GetByteCount(result) > MaximumIdentityUtf8Bytes)
                    throw new ArgumentOutOfRangeException(name,
                        "Identity exceeds the UTF-8 byte limit");
                return result;
            }
            catch (Exception exception)
            {
                if (PptCOMServer.IsDisconnectedComObject(exception)) throw;
                if (IsBusy(exception) || exception is ArgumentOutOfRangeException) throw;
                return string.Empty;
            }
        }

        private long TryGetHwnd(object slideShowWindow)
        {
            try
            {
                return GetInt64(slideShowWindow, "HWND");
            }
            catch (Exception exception)
            {
                if (PptCOMServer.IsDisconnectedComObject(exception)) throw;
                if (IsBusy(exception)) throw;
                return 0;
            }
        }

        private static string ResolveProvider(string applicationName,
            string applicationCaption)
        {
            string value = (applicationName + " " + applicationCaption).ToUpperInvariant();
            if (value.IndexOf("WPS", StringComparison.Ordinal) >= 0 ||
                value.IndexOf("WPP", StringComparison.Ordinal) >= 0)
                return "Wps";
            if (value.IndexOf("POWERPOINT", StringComparison.Ordinal) >= 0)
                return "PowerPoint";
            return "Unknown";
        }

        private sealed class CurrentShowValue
        {
            public bool EndScreen;
            public bool Done;
            public bool HasCurrentSlideId;
            public int CurrentSlideId;
            public string FailureStatus;
        }

        private CurrentShowValue ReadCurrentShow(object slideShowWindow,
            PresentationDescriptorValue descriptor, bool inspectState)
        {
            var result = new CurrentShowValue();
            object view = null;
            object currentSlide = null;
            try
            {
                view = accessor.GetProperty(slideShowWindow, "View");
                int? state = null;
                if (inspectState)
                {
                    try
                    {
                        state = PptCOMServer.ParseShowState(GetScalar(view, "State"));
                        result.Done = result.EndScreen = state == 5;
                    }
                    catch (Exception exception)
                    {
                        // 仅缺少 State 成员时可继续读页。属性执行失败不能降为缺成员。
                        if (!PptCOMServer.IsMissingComMember(exception)) throw;
                    }
                }
                if (!result.EndScreen)
                {
                    try { currentSlide = accessor.GetProperty(view, "Slide"); }
                    catch (COMException error)
                    {
                        if (!inspectState || !PptCOMServer.IsUnavailableShowSlide(error, state)) throw;
                        result.EndScreen = true;
                        descriptor.currentPage = 0;
                        return result;
                    }
                    descriptor.currentPage = GetInt32(currentSlide, "SlideIndex");
                    // 原始页 -1 在描述符里用 0 表示，结束页没有当前 SlideID，仍须全量校验真实页。
                    if (inspectState && descriptor.currentPage == -1)
                    {
                        result.EndScreen = true;
                        descriptor.currentPage = 0;
                        return result;
                    }
                    try
                    {
                        result.CurrentSlideId = GetInt32(currentSlide, "SlideID");
                        result.HasCurrentSlideId = result.CurrentSlideId > 0;
                    }
                    catch (Exception exception)
                    {
                        if (IsBusy(exception) || PptCOMServer.IsDisconnectedComObject(exception)) throw;
                        result.HasCurrentSlideId = false;
                    }
                }
            }
            catch (Exception exception)
            {
                if (PptCOMServer.IsDisconnectedComObject(exception)) throw;
                result.FailureStatus = IsBusy(exception) ? "TransientBusy" : "Unavailable";
            }
            finally
            {
                // 每次 object-valued COM 返回都是独立 acquisition，按子到父释放。
                accessor.Release(currentSlide);
                accessor.Release(view);
            }
            return result;
        }

        public PresentationDescriptorValue ReadFastShow(object presentation,
            object slideShowWindow, PresentationDescriptorValue stableTopology,
            out string pageStatus, out bool requiresFullTopology)
        {
            pageStatus = "Unknown";
            requiresFullTopology = false;
            PresentationDescriptorValue descriptor = stableTopology.Clone();
            // 重读中途忙碌时只保留本次已读出的真实页码，用于识别与 owner 的冲突。
            descriptor.currentPage = 0;
            bool metadataFailed = false;
            try
            {
                // COM identity 不随另存/首次保存改变；每次复用前读取新鲜标量，不枚举全文稿。
                descriptor.fullName = TryGetString(presentation, "FullName");
                descriptor.presentationName = TryGetString(presentation, "Name");
            }
            catch (Exception exception)
            {
                if (PptCOMServer.IsDisconnectedComObject(exception)) throw;
                // 身份读取失败时不发布 clone 中的旧路径，busy 仍沿既有独立期限重试。
                metadataFailed = true;
                descriptor = PresentationDescriptorValue.CreateStatus(
                    IsBusy(exception) ? "TransientBusy" : "Unavailable", stableTopology.bindingRevision);
            }
            if (!metadataFailed && (!string.Equals(descriptor.fullName, stableTopology.fullName, StringComparison.Ordinal) ||
                !string.Equals(descriptor.presentationName, stableTopology.presentationName, StringComparison.Ordinal)))
            {
                requiresFullTopology = true;
                return PresentationDescriptorValue.CreateStatus("Unavailable", stableTopology.bindingRevision);
            }
            CurrentShowValue current = ReadCurrentShow(slideShowWindow, descriptor, true);
            if (current.FailureStatus != null)
            {
                var failed = PresentationDescriptorValue.CreateStatus(current.FailureStatus, stableTopology.bindingRevision);
                if (descriptor.currentPage > 0) failed.currentPage = descriptor.currentPage;
                return failed;
            }

            object slides = null;
            try
            {
                slides = accessor.GetProperty(presentation, "Slides");
                descriptor.totalPage = GetInt32(slides, "Count");
            }
            catch (Exception exception)
            {
                if (PptCOMServer.IsDisconnectedComObject(exception)) throw;
                if (current.Done) pageStatus = "EndScreen";
                var failed = PresentationDescriptorValue.CreateStatus(
                    IsBusy(exception) ? "TransientBusy" : "Unavailable", stableTopology.bindingRevision);
                if (descriptor.currentPage > 0) failed.currentPage = descriptor.currentPage;
                return failed;
            }
            finally
            {
                accessor.Release(slides);
            }

            if (current.Done || (current.EndScreen && descriptor.totalPage > 0 && descriptor.totalPage <= MaximumSlides))
                pageStatus = "EndScreen";
            if (metadataFailed)
            {
                if (descriptor.totalPage <= 0 || descriptor.totalPage > MaximumSlides ||
                    descriptor.currentPage < 0 || descriptor.currentPage > descriptor.totalPage)
                    return PresentationDescriptorValue.CreateStatus(descriptor.status, stableTopology.bindingRevision);
                return descriptor;
            }
            // 当前身份、页数或结束状态有一项不能由完整缓存证明，就必须回到完整校验。
            if (current.EndScreen || descriptor.totalPage != stableTopology.totalPage ||
                descriptor.totalPage <= 0 || descriptor.totalPage > MaximumSlides ||
                descriptor.currentPage <= 0 || descriptor.currentPage > descriptor.totalPage ||
                !current.HasCurrentSlideId ||
                stableTopology.slideIds[descriptor.currentPage - 1] != current.CurrentSlideId)
            {
                requiresFullTopology = true;
                descriptor.status = "Unavailable";
                descriptor.currentSlideId = null;
                descriptor.slideIds = new int[0];
                return descriptor;
            }

            descriptor.currentSlideId = current.CurrentSlideId;
            descriptor.status = "StableSlideIds";
            pageStatus = "Valid";
            return ValidateIdentity(descriptor, ref pageStatus);
        }

        public PresentationDescriptorValue Read(object application,
            object presentation, object slideShowWindow, long bindingRevision)
        {
            string ignored;
            var result = Read(application, presentation, slideShowWindow, bindingRevision, false, out ignored);
            return ValidateIdentity(result, ref ignored);
        }

        public PresentationDescriptorValue ReadShow(object application,
            object presentation, object slideShowWindow, long bindingRevision, out string pageStatus)
        {
            var result = Read(application, presentation, slideShowWindow, bindingRevision, true, out pageStatus);
            return ValidateIdentity(result, ref pageStatus);
        }

        private static PresentationDescriptorValue ValidateIdentity(
            PresentationDescriptorValue descriptor, ref string pageStatus)
        {
            if ((descriptor.status == "StableSlideIds" || descriptor.status == "PageIndexFallback") &&
                descriptor.fullName.Length == 0 &&
                descriptor.presentationName.Length == 0)
            {
                // 保留本次 fresh 页码供基础控件使用，缺身份绝不生成墨迹 ready。
                descriptor.status = "Unavailable";
                descriptor.currentSlideId = null;
                descriptor.slideIds = new int[0];
                if (pageStatus != "EndScreen") pageStatus = "Unknown";
            }
            return descriptor;
        }

        private PresentationDescriptorValue Read(object application,
            object presentation, object slideShowWindow, long bindingRevision,
            bool inspectState, out string pageStatus)
        {
            pageStatus = "Unknown";
            bool endScreen = false;
            bool metadataFailed = false;
            PresentationDescriptorValue descriptor =
                PresentationDescriptorValue.CreateStatus("Unavailable", bindingRevision);
            if (application == null || presentation == null || slideShowWindow == null)
                return descriptor;

            try
            {
                string applicationName = TryGetString(application, "Name");
                string applicationCaption = TryGetString(application, "Caption");
                descriptor.provider = ResolveProvider(applicationName, applicationCaption);
                descriptor.fullName = TryGetString(presentation, "FullName");
                descriptor.presentationName = TryGetString(presentation, "Name");
                // 名称只影响持久化身份，不能挡住仍然有效的基本页码与对象定向控制。
                descriptor.slideShowHwnd = windowResolver == null ? TryGetHwnd(slideShowWindow) :
                    windowResolver(application, presentation, slideShowWindow);
                if (descriptor.slideShowHwnd != 0 && processIdResolver != null)
                    descriptor.applicationProcessId = processIdResolver(
                        new IntPtr(descriptor.slideShowHwnd));
            }
            catch (Exception exception)
            {
                if (PptCOMServer.IsDisconnectedComObject(exception)) throw;
                descriptor = PresentationDescriptorValue.CreateStatus(
                    IsBusy(exception) ? "TransientBusy" : "Unavailable", bindingRevision);
                if (!inspectState) return descriptor;
                // 辅助信息故障不能吞掉本轮独立的页状态，也不能授予墨迹身份。
                metadataFailed = true;
            }

            CurrentShowValue current = ReadCurrentShow(slideShowWindow, descriptor, inspectState);
            if (current.FailureStatus != null)
            {
                descriptor.status = current.FailureStatus;
                return descriptor;
            }
            endScreen = current.EndScreen;
            if (current.Done) pageStatus = "EndScreen";
            bool hasCurrentSlideId = current.HasCurrentSlideId;
            int currentSlideId = current.CurrentSlideId;

            object slides = null;
            try
            {
                slides = accessor.GetProperty(presentation, "Slides");
                descriptor.totalPage = GetInt32(slides, "Count");
                if (descriptor.totalPage <= 0 || descriptor.totalPage > MaximumSlides ||
                    (!endScreen && (descriptor.currentPage <= 0 ||
                        descriptor.currentPage > descriptor.totalPage)))
                    return PresentationDescriptorValue.CreateStatus(
                        "Unavailable", bindingRevision);

                // 结束页没有 View.Slide；同次枚举真实 SlideID，供 native 冷启动时验证文稿。
                if (endScreen)
                    pageStatus = "EndScreen";

                if (metadataFailed) return descriptor;
                if (!endScreen && !hasCurrentSlideId)
                {
                    descriptor.status = "PageIndexFallback";
                    pageStatus = "Valid";
                    return descriptor;
                }

                int[] slideIds = new int[descriptor.totalPage];
                HashSet<int> uniqueIds = new HashSet<int>();
                for (int index = 1; index <= descriptor.totalPage; ++index)
                {
                    object slide = null;
                    try
                    {
                        slide = accessor.GetItem(slides, index);
                        int slideIndex = GetInt32(slide, "SlideIndex");
                        int slideId = GetInt32(slide, "SlideID");
                        if (slideIndex != index || slideId <= 0 ||
                            !uniqueIds.Add(slideId))
                            throw new InvalidOperationException("Invalid SlideID topology");
                        slideIds[index - 1] = slideId;
                    }
                    finally
                    {
                        accessor.Release(slide);
                    }
                }
                if (!endScreen && slideIds[descriptor.currentPage - 1] != currentSlideId)
                    throw new InvalidOperationException("Current SlideID does not match topology");

                descriptor.currentSlideId = endScreen ? (int?)null : currentSlideId;
                descriptor.slideIds = slideIds;
                descriptor.status = "StableSlideIds";
                if (!endScreen)
                    pageStatus = "Valid";
                return descriptor;
            }
            catch (Exception exception)
            {
                if (PptCOMServer.IsDisconnectedComObject(exception)) throw;
                if (IsBusy(exception))
                {
                    descriptor.status = "TransientBusy";
                    descriptor.currentSlideId = null;
                    descriptor.slideIds = new int[0];
                    return descriptor;
                }
                if (metadataFailed) return descriptor;
                if (endScreen && descriptor.totalPage > 0 && descriptor.totalPage <= MaximumSlides)
                {
                    // 已确认结束状态与同次总页数，但没有可信拓扑；仅保留基础结束页显示证据。
                    descriptor.status = "Unavailable";
                    descriptor.currentSlideId = null;
                    descriptor.slideIds = new int[0];
                    pageStatus = "EndScreen";
                    return descriptor;
                }
                // 当前页序号来自同一次 View.Slide；拓扑失败时只做显式页码退化。
                if (descriptor.currentPage > 0 && descriptor.totalPage >= descriptor.currentPage)
                {
                    descriptor.status = "PageIndexFallback";
                    descriptor.currentSlideId = null;
                    descriptor.slideIds = new int[0];
                    pageStatus = "Valid";
                    return descriptor;
                }
                return PresentationDescriptorValue.CreateStatus(
                    "Unavailable", bindingRevision);
            }
            finally
            {
                accessor.Release(slides);
            }
        }
    }

    internal static class PresentationDescriptorJson
    {
        public static string Serialize(PresentationDescriptorValue descriptor)
        {
            JavaScriptSerializer serializer = new JavaScriptSerializer();
            serializer.MaxJsonLength = 1024 * 1024;
            return serializer.Serialize(descriptor);
        }

        public static string SerializeUnavailable(long bindingRevision)
        {
            try
            {
                return Serialize(PresentationDescriptorValue.CreateStatus(
                    "Unavailable", bindingRevision));
            }
            catch
            {
                try
                {
                    // 最后回退不依赖 serializer，避免 COM getter 把托管异常穿过 ABI。
                    return "{\"schemaVersion\":1,\"provider\":\"Unknown\"," +
                        "\"status\":\"Unavailable\",\"fullName\":\"\"," +
                        "\"presentationName\":\"\",\"applicationProcessId\":0," +
                        "\"slideShowHwnd\":0,\"currentPage\":0,\"totalPage\":0," +
                        "\"currentSlideId\":null,\"slideIds\":[],\"bindingRevision\":" +
                        bindingRevision.ToString(CultureInfo.InvariantCulture) + "}";
                }
                catch
                {
                    return "{\"schemaVersion\":1,\"provider\":\"Unknown\",\"status\":\"Unavailable\",\"fullName\":\"\",\"presentationName\":\"\",\"applicationProcessId\":0,\"slideShowHwnd\":0,\"currentPage\":0,\"totalPage\":0,\"currentSlideId\":null,\"slideIds\":[],\"bindingRevision\":0}";
                }
            }
        }
    }
}
