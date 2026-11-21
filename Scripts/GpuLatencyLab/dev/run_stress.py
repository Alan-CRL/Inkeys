import ctypes, subprocess, sys, time, os
# 启动 StressLoad（带状态与帧日志参数）运行若干秒，期间读一次快照，然后发 WM_CLOSE 正常关闭并打印退出码。
exe, outdir, seconds = sys.argv[1], sys.argv[2], float(sys.argv[3])
os.makedirs(outdir, exist_ok=True)
status = os.path.join(outdir, '状态 status.txt')   # 含中文与空格的路径
frames = os.path.join(outdir, 'frames 帧.csv')
qpf = ctypes.c_longlong(); ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(qpf))
def qpc_ms():
    c = ctypes.c_longlong(); ctypes.windll.kernel32.QueryPerformanceCounter(ctypes.byref(c)); return c.value * 1000.0 / qpf.value
p = subprocess.Popen([exe, '--cpu', '0', '--gpu', '4', '--status-file', status, '--frame-log', frames])
t0 = qpc_ms()
time.sleep(seconds / 2)
print('mid-snapshot seq line:', [l for l in open(status, encoding='utf-8').read().splitlines() if l.startswith(('seq', 'state', 'frames='))])
time.sleep(seconds / 2)
t1 = qpc_ms()
hwnd = ctypes.windll.user32.FindWindowW('InkeysStressLoadWindow', None)
ctypes.windll.user32.PostMessageW(hwnd, 0x0010, 0, 0)
print('exit', p.wait(10), 'window', hex(hwnd or 0))
print('window qpc', '%.3f %.3f' % (t0, t1))
