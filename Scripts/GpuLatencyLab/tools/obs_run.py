import json, os, secrets, socket, subprocess, sys, time
WORK = os.path.join(os.environ.get("TEMP", "."), "inkeys-gpu-latency")  # 临时文件与 OBS 配置备份所在目录
os.makedirs(os.path.join(WORK, "wpr"), exist_ok=True)
# OBS 对照包装：临时开启 obs-websocket（仅本机、临时随机密码、端口 4466）→ 启动 OBS → 运行 exp-obs2.py → 关闭 OBS → 原样还原配置。
T = os.path.dirname(os.path.abspath(__file__))
CFG = os.path.expandvars(r'%APPDATA%\obs-studio\plugin_config\obs-websocket\config.json')
OBS_DIR = r'C:\Program Files\obs-studio\bin\64bit'
PWFILE = os.path.join(WORK, 'obs-pw.txt')
original = open(CFG, 'rb').read()
backup = open(os.path.join(WORK, 'obs-websocket-config.json.bak'), 'rb').read()
assert original == backup, 'websocket config differs from the saved backup; refusing to touch it'
obs = None
try:
    cfg = json.loads(original)
    password = secrets.token_urlsafe(16)
    cfg.update(server_enabled=True, server_port=4466, auth_required=True, server_password=password)
    open(CFG, 'w', encoding='utf-8').write(json.dumps(cfg, indent=2))
    open(PWFILE, 'w').write(password)
    obs = subprocess.Popen([os.path.join(OBS_DIR, 'obs64.exe'), '--disable-shutdown-check', '--minimize-to-tray'], cwd=OBS_DIR)
    for _ in range(60):
        try:
            socket.create_connection(('127.0.0.1', 4466), timeout=1).close(); break
        except OSError: time.sleep(0.5)
    time.sleep(3)
    subprocess.run([sys.executable, '-I', os.path.join(T, 'exp-obs2.py')] + sys.argv[1:])
finally:
    if obs:
        subprocess.run(['taskkill', '/PID', str(obs.pid)], capture_output=True)
        try: obs.wait(15)
        except subprocess.TimeoutExpired: subprocess.run(['taskkill', '/F', '/PID', str(obs.pid)], capture_output=True)
    open(CFG, 'wb').write(original)
    if os.path.exists(PWFILE): os.remove(PWFILE)
    print('restored websocket config:', open(CFG, 'rb').read() == original)
