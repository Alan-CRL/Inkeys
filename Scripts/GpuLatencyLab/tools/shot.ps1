param([string]$Out = "$env:TEMP\inkeys-gpu-latency\shot.png", [double]$Scale = 0.5)
# 截取主屏（物理像素）并缩放保存，供 Claude 查看界面状态。
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class Dpi { [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr v);
  [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i); }
"@
[Dpi]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null
$w = [Dpi]::GetSystemMetrics(0); $h = [Dpi]::GetSystemMetrics(1)
$bmp = New-Object System.Drawing.Bitmap $w, $h
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen(0, 0, 0, 0, $bmp.Size)
$sw = [int]($w * $Scale); $sh = [int]($h * $Scale)
$small = New-Object System.Drawing.Bitmap $sw, $sh
$g2 = [System.Drawing.Graphics]::FromImage($small)
$g2.InterpolationMode = 'HighQualityBicubic'
$g2.DrawImage($bmp, 0, 0, $sw, $sh)
$small.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
"screen ${w}x${h} -> $Out (scale $Scale)"
