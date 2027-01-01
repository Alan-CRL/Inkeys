using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;

namespace PptCOM
{
    // COM 读不到放映窗口句柄时，按标题识别放映窗口。结果只用于焦点、定位、绑定优先级和关闭检测，不决定能否书写。
    internal sealed class SlideShowWindowEvidence
    {
        public IntPtr Handle;
        public string ProcessName;
        public string ClassName;
        public string Title;
        public bool CoversMonitor;

        // 统一模板：<含 WPS 或 PowerPoint 的文字> - [<文稿名>]；PowerPoint 新版没有方括号，文稿名可以缺失。
        private static readonly Regex TitleTemplate = new Regex(
            @"^(?<program>.*?)\s+[-–—](?:\s+(?<document>.*?))?\s*$", RegexOptions.Singleline | RegexOptions.CultureInvariant);
        private static readonly string[] ShowMarkers = { "幻灯片放映", "Slide Show" };

        private bool named, marked;

        public static IList<string> DocumentNames(string fullName, string presentationName)
        {
            var names = new List<string>();
            foreach (string source in new[] { fullName, presentationName })
            {
                if (string.IsNullOrWhiteSpace(source)) continue;
                try
                {
                    string name = Path.GetFileName(source);
                    if (string.IsNullOrWhiteSpace(name)) continue;
                    names.Add(name);
                    string bare = Path.GetFileNameWithoutExtension(name);
                    if (!string.IsNullOrWhiteSpace(bare) && bare != name) names.Add(bare);
                }
                catch (ArgumentException) { } // 名称含路径不允许的字符时只是少一项依据。
            }
            return names;
        }

        public static IntPtr Select(IEnumerable<SlideShowWindowEvidence> windows, IList<string> documents,
            IntPtr previous, out string reason)
        {
            var pool = new List<SlideShowWindowEvidence>();
            int best = 0;
            foreach (var window in windows)
            {
                if (window.Handle == IntPtr.Zero || !window.Classify(documents)) continue;
                // WPS 2013 的编辑窗口与放映窗口同进程、同类名、同模板，没有放映字样时须铺满屏幕。
                if (!window.marked && !window.CoversMonitor) continue;
                // 文稿名相符优先，其次是放映字样。未保存文稿在其他语言里的标题无法预知，名字缺失或不符只降低优先级。
                int rank = (window.named ? 3 : 1) + (window.marked ? 1 : 0);
                if (rank < best) continue;
                if (rank > best) { pool.Clear(); best = rank; }
                pool.Add(window);
            }
            SlideShowWindowEvidence selected = pool.Count == 1 ? pool[0] : pool.Find(item => item.Handle == previous);
            reason = selected != null ? "class=" + selected.ClassName : pool.Count == 0 ? "reason=no-match" : "reason=ambiguous";
            return selected != null ? selected.Handle : IntPtr.Zero;
        }

        private static bool Contains(string text, string value)
        { return text.IndexOf(value, StringComparison.OrdinalIgnoreCase) >= 0; }

        private static bool IsPowerPointShowClass(string name)
        { return string.Equals(name, "screenClass", StringComparison.OrdinalIgnoreCase); }

        private static bool IsWpsShowClass(string name)
        {
            return name == "QWidget" || (name.StartsWith("Qt", StringComparison.Ordinal) &&
                name.EndsWith("WindowIcon", StringComparison.Ordinal));
        }

        private bool Classify(IList<string> documents)
        {
            string className = ClassName ?? "", title = Title ?? "";
            Match match = TitleTemplate.Match(title);
            string program = match.Groups["program"].Value, document = match.Groups["document"].Value;
            // 产品名与放映字样只看分隔符之前，文稿名里出现同样文字不算。
            bool product = match.Success && (Contains(program, "WPS") || Contains(program, "PowerPoint"));
            named = false;
            foreach (string name in documents)
                if (product ? string.Equals(document, name, StringComparison.OrdinalIgnoreCase) ||
                        document.StartsWith("[" + name + "]", StringComparison.OrdinalIgnoreCase)
                    : Contains(title, name)) { named = true; break; }

            // screenClass 只用于放映窗口，不依赖界面语言；兼容程序没有产品名时仍须写有当前文稿。
            if (IsPowerPointShowClass(className)) { marked = true; return product || named; }
            marked = Array.Exists(ShowMarkers, marker => Contains(program, marker));
            return product && IsWpsShowClass(className) && ProcessName != null &&
                (ProcessName.StartsWith("wps", StringComparison.OrdinalIgnoreCase) ||
                    ProcessName.StartsWith("wpp", StringComparison.OrdinalIgnoreCase));
        }

        public static IList<SlideShowWindowEvidence> Capture()
        {
            var windows = new List<SlideShowWindowEvidence>();
            EnumWindows((handle, parameter) =>
            {
                if (!IsWindowVisible(handle)) return true;
                var className = new StringBuilder(256);
                GetClassName(handle, className, className.Capacity);
                string name = className.ToString();
                if (!IsPowerPointShowClass(name) && !IsWpsShowClass(name)) return true;
                var title = new StringBuilder(GetWindowTextLength(handle) + 1);
                GetWindowText(handle, title, title.Capacity);
                windows.Add(new SlideShowWindowEvidence { Handle = handle, ClassName = name, Title = title.ToString(),
                    ProcessName = ReadProcessName(handle), CoversMonitor = ReadCoversMonitor(handle) });
                return true;
            }, IntPtr.Zero);
            return windows;
        }

        private static string ReadProcessName(IntPtr handle)
        {
            try
            {
                uint processId;
                if (GetWindowThreadProcessId(handle, out processId) == 0) return null;
                using (Process process = Process.GetProcessById((int)processId)) return process.ProcessName;
            }
            catch { return null; } // 窗口可在枚举期间关闭。
        }

        private static bool ReadCoversMonitor(IntPtr handle)
        {
            const int tolerance = 2;
            Rect window;
            var monitor = new MonitorInfo { Size = Marshal.SizeOf(typeof(MonitorInfo)) };
            return GetWindowRect(handle, out window) && GetMonitorInfo(MonitorFromWindow(handle, 2), ref monitor) &&
                window.Left <= monitor.Bounds.Left + tolerance && window.Top <= monitor.Bounds.Top + tolerance &&
                window.Right >= monitor.Bounds.Right - tolerance && window.Bottom >= monitor.Bounds.Bottom - tolerance;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct Rect { public int Left, Top, Right, Bottom; }
        [StructLayout(LayoutKind.Sequential)]
        private struct MonitorInfo { public int Size; public Rect Bounds, Work; public uint Flags; }
        private delegate bool EnumWindowsProc(IntPtr window, IntPtr parameter);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool EnumWindows(EnumWindowsProc callback, IntPtr parameter);
        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool IsWindowVisible(IntPtr window);
        [DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetClassName(IntPtr window, StringBuilder name, int maximum);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetWindowText(IntPtr window, StringBuilder text, int maximum);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetWindowTextLength(IntPtr window);
        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetWindowRect(IntPtr window, out Rect bounds);
        [DllImport("user32.dll")]
        private static extern IntPtr MonitorFromWindow(IntPtr window, uint flags);
        [DllImport("user32.dll", EntryPoint = "GetMonitorInfoW")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetMonitorInfo(IntPtr monitor, ref MonitorInfo info);
    }
}
