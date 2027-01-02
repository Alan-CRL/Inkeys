"""真机探测：复制一份测试目录，开或关超级置顶，启动 Inkeys，等探测插件跑完后退出并打印结果。
用法：python run.py <Inkeys.exe 所在目录> <on|off> <LayerProbe.dll>
不改动原测试目录。开超级置顶时 Inkeys 会以 UIAccess 重新拉起自己。"""
import ctypes, json, shutil, subprocess, sys, time
from pathlib import Path
source, mode, dll = Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3])
repo = next(folder for folder in Path(__file__).resolve().parents if (folder / "InkeysRepo.sln").exists())
root = repo / "Build" / "LayerProbe" / (source.name + "-" + mode + "-" + time.strftime("%H%M%S"))
(root / "Inkeys" / "Config").mkdir(parents=True)
for name in ("Inkeys.exe", "PptCOM.dll"): shutil.copy2(source / name, root)
config = json.loads((source / "Inkeys/Config/main.json").read_text(encoding="utf-8-sig"))
config["PlugIn"]["SuperTop"]["Enable"] = mode == "on"
config["PlugIn"]["ThirdParty"].update(Enable=True, Enabled=["probe.layer"], AutoDisabled=[])
(root / "Inkeys/Config/main.json").write_text(json.dumps(config, ensure_ascii=False, indent="\t"), encoding="utf-8")
plugin = root / "Inkeys/Plugin/probe.layer"; (plugin / "bin/x64").mkdir(parents=True); shutil.copy2(dll, plugin / "bin/x64/LayerProbe.dll")
(plugin / "plugin.json").write_text(json.dumps({"manifestVersion": 1, "id": "probe.layer", "name": "Layer probe", "version": "1.0.0", "sdk": "0.2.1", "entry": {"type": "native", "x64": "bin/x64/LayerProbe.dll"}}), encoding="utf-8")
subprocess.Popen([str(root / "Inkeys.exe")], cwd=root)
text, end = "", time.time() + 75
while time.time() < end:
    time.sleep(1)
    logs = sorted((plugin / "Logs").glob("*.log"))
    text = logs[-1].read_text(encoding="utf-8", errors="replace") if logs else ""
    if "完成 不符=" in text: break
def pids():
    query = "Get-CimInstance Win32_Process -Filter \"Name='Inkeys.exe'\" | ForEach-Object { \"$($_.ProcessId)|$($_.ExecutablePath)\" }"
    out = subprocess.run(["powershell", "-NoProfile", "-Command", query], capture_output=True, text=True).stdout
    return [line.split("|")[0] for line in out.splitlines() if str(root).lower() in line.lower()]
mine = pids()
for pid in mine: subprocess.run(["taskkill", "/PID", pid], capture_output=True)  # 先请它正常退出
for _ in range(10):
    if not pids(): break
    time.sleep(1)
left = pids()
for pid in left: subprocess.run(["taskkill", "/F", "/PID", pid], capture_output=True)
host = sorted((root / "Inkeys/Logs").glob("*.log"))
print("目录", root, "| 进程", mine, "| 强制结束", left)
print(text if text else "没有插件日志")
for log in host:
    for line in log.read_text(encoding="utf-8", errors="replace").splitlines():
        if any(k in line for k in ("uiAccess", "[ExternalWindow]", "SettingOwner", "error=87", "rolled")): print("宿主|", line[:230])
