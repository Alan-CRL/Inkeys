"""本机看板：汇总所有工作树的运行进度与历史，处理前台用例的批准，并在解锁后触发补跑。"""
import contextlib
import http.server
import json
import os
import secrets
import signal
import sqlite3
import statistics
import subprocess
import sys
import threading
import time
import urllib.parse
import urllib.request

from . import store, win32
from .environment import Sensor

PORTS = range(47831, 47836)
SIGNATURE = "inkeys-test-dashboard"
IDLE_SECONDS = 1800
TYPES = {".png": "image/png", ".json": "application/json", ".xml": "application/xml", ".log": "text/plain", ".txt": "text/plain",
         ".csv": "text/plain", ".jsonl": "text/plain"}


def code_version():
    """看板自身代码的版本：源文件的修改时间。更新后旧进程应当让位。"""
    folder = os.path.dirname(os.path.abspath(__file__))
    return "%x" % max(os.stat(os.path.join(folder, n)).st_mtime_ns for n in os.listdir(folder) if n.endswith((".py", ".html")))


VERSION = code_version()


def ping(port, timeout=0.4):
    """返回该端口上看板的信息；不是看板时返回空字典。"""
    try:
        with urllib.request.urlopen("http://127.0.0.1:%d/api/ping" % port, timeout=timeout) as reply:
            data = json.load(reply)
            return data if data.get("name") == SIGNATURE else {}
    except (OSError, ValueError):
        return {}


def find():
    return next((port for port in PORTS if ping(port)), None)


def ensure(root):
    """看板没有运行就在后台启动，返回地址；启动失败不影响测试。"""
    port = find()
    if port:
        current = ping(port)
        # 只替换本工作树启动的旧版本；别的工作树的看板照常共用，避免两边来回重启。
        if current.get("version") != VERSION and os.path.normcase(current.get("root", root)) == os.path.normcase(root) and current.get("pid"):
            try:
                os.kill(current["pid"], signal.SIGTERM)  # Windows 上等同于结束进程；看板没有需要保存的状态
                time.sleep(0.3)
                port = None
            except OSError:
                pass
    if port is None:
        try:
            # 脱离当前进程的作业与控制台，这样 agent 的命令结束后看板仍在。
            subprocess.Popen([sys.executable, os.path.join(root, "Tests", "run.py"), "--serve"], cwd=root, stdin=subprocess.DEVNULL,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, close_fds=True, creationflags=0x8 | 0x200 | 0x01000000)
        except OSError:
            try:
                subprocess.Popen([sys.executable, os.path.join(root, "Tests", "run.py"), "--serve"], cwd=root, stdin=subprocess.DEVNULL,
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, close_fds=True, creationflags=0x8 | 0x200)
            except OSError:
                return ""
        for _ in range(20):
            time.sleep(0.15)
            port = find()
            if port:
                break
    return "http://127.0.0.1:%d/" % port if port else ""


class Trees:
    """各工作树的事件库。用时打开、用完即关：长期打开会占住文件，使用户无法删除工作树。"""

    def __init__(self, root):
        self.root, self.known, self.checked = root, [], 0.0

    def paths(self):
        if time.time() - self.checked > 20:
            self.checked = time.time()
            self.known = store.worktrees(self.root)
        return [p for p in self.known if os.path.exists(store.path_of(p))]

    def locate(self, tree):
        """tree 必须是已知工作树，防止请求指向任意路径。"""
        match = next((p for p in self.paths() if os.path.normcase(p) == os.path.normcase(os.path.normpath(tree))), None)
        if match is None:
            raise KeyError(tree)
        return match

    @contextlib.contextmanager
    def open(self, tree):
        path = self.locate(tree)
        database = store.Store(store.path_of(path), create=False)
        try:
            yield path, database
        finally:
            database.close()

    def each(self):
        for path in self.paths():
            try:
                with self.open(path) as opened:
                    yield opened
            except (KeyError, OSError, sqlite3.Error):
                continue  # 工作树刚被删除，或数据库正在建立

    def stamp(self):
        """各事件库文件的大小与修改时间，用来判断有没有变化，不必打开数据库。"""
        parts = []
        for path in self.paths():
            for suffix in ("", "-wal"):
                try:
                    status = os.stat(store.path_of(path) + suffix)
                    parts += [path + suffix, status.st_size, status.st_mtime_ns]
                except OSError:
                    parts.append(path + suffix)
        return parts


def _counts(database, run):
    return {r["state"]: r["n"] for r in database.rows("SELECT state, count(*) AS n FROM results WHERE run=? GROUP BY state", run)}


def _details(row):
    for key in ("detail", "tags", "environment", "payload"):
        if isinstance(row.get(key), str):
            try:
                row[key] = json.loads(row[key])
            except ValueError:
                pass
    return row


class Board:
    def __init__(self, root):
        self.root, self.trees = root, Trees(root)
        self.sensor = Sensor()
        self.sensor.start()
        self.clients = 0
        self.touched = time.time()
        self.slow_cache = (0.0, [], [])
        self.unlocked_since = None

    def snapshot(self):
        active, history, requests = [], [], []
        for tree, database in self.trees.each():
            name = os.path.basename(tree)
            for row in database.rows("SELECT * FROM runs WHERE ended IS NULL ORDER BY started DESC"):
                if not win32.process_alive(row["pid"], row["created"]):
                    continue
                row["name"], row["counts"] = name, _counts(database, row["id"])
                row["running"] = database.rows("SELECT case_id, title, started FROM results WHERE run=? AND state='running' ORDER BY started", row["id"])
                row["bad"] = database.rows("SELECT case_id, title, state, reason FROM results WHERE run=? AND state IN ('failed','crashed','timeout','flaky') ORDER BY started", row["id"])
                active.append(_details(row))
            for row in database.rows("SELECT * FROM runs WHERE ended IS NOT NULL AND total IS NOT NULL ORDER BY started DESC LIMIT 25"):
                row["name"], row["counts"] = name, _counts(database, row["id"])
                history.append(_details(row))
            for row in database.rows("SELECT * FROM requests WHERE state='pending' ORDER BY requested DESC") + database.rows(
                    "SELECT * FROM requests WHERE kind='baseline' AND state IN ('approved','denied','reverted') AND decided>? ORDER BY decided DESC LIMIT 200", time.time() - 7 * 86400):
                requests.append(_details(dict(row, tree=tree, name=name)))
        history.sort(key=lambda r: -r["started"])
        slow, flaky = self._statistics()
        available, total = win32.memory()
        return {"now": time.time(), "environment": {"locked": self.sensor.state["locked"], "display": self.sensor.state["display"],
                "cpu": round(self.sensor._load), "memory": [round(available), round(total)]},
                "active": active, "history": history[:40], "requests": requests, "slow": slow, "flaky": flaky,
                "trees": [os.path.basename(p) for p in self.trees.paths()]}

    def _statistics(self):
        """最慢与不稳定用例，十秒算一次即可。"""
        if time.time() - self.slow_cache[0] < 10:
            return self.slow_cache[1:]
        durations, unstable = {}, {}
        since = time.time() - 14 * 86400
        for _tree, database in self.trees.each():
            for row in database.rows("SELECT case_id, title, seconds FROM results WHERE state='passed' AND started>? ORDER BY started DESC LIMIT 6000", since):
                durations.setdefault(row["case_id"], (row["title"], []))[1].append(row["seconds"])
            for row in database.rows("SELECT case_id, title, reason, started, run FROM results WHERE state='flaky' AND started>? ORDER BY started DESC", since):
                item = unstable.setdefault(row["case_id"], dict(row, count=0))
                item["count"] += 1
        slow = sorted(({"case_id": c, "title": t, "seconds": round(statistics.median(v[:9]), 1), "runs": len(v)} for c, (t, v) in durations.items()),
                      key=lambda r: -r["seconds"])[:10]
        self.slow_cache = time.time(), slow, sorted(unstable.values(), key=lambda r: -r["count"])[:20]
        return self.slow_cache[1:]

    def signature(self):
        parts = [self.sensor.state["locked"], self.sensor.state["display"]]
        return parts + self.trees.stamp()

    def run_detail(self, tree, run):
        with self.trees.open(tree) as (path, database):
            rows = database.rows("SELECT * FROM runs WHERE id=?", run)
            if not rows:
                raise KeyError(run)
            results = [_details(r) for r in database.rows("SELECT * FROM results WHERE run=? ORDER BY started", run)]
            for row in results:
                row["images"] = self._images(path, row.get("dir"))
            return dict(_details(rows[0]), tree=path, name=os.path.basename(path), results=results, counts=_counts(database, run))

    @staticmethod
    def _images(tree, folder):
        found = []
        if folder and os.path.isdir(folder):
            for base, _, names in os.walk(folder):
                found += [os.path.relpath(os.path.join(base, n), tree) for n in names if n.lower().endswith(".png")]
                if len(found) > 60:
                    break
        return sorted(found)[:60]

    def case_history(self, case):
        rows = []
        for tree, database in self.trees.each():
            rows += [dict(r, name=os.path.basename(tree), tree=tree) for r in database.rows(
                "SELECT run, state, started, seconds, reason FROM results WHERE case_id=? AND started IS NOT NULL ORDER BY started DESC LIMIT 60", case)]
        return sorted(rows, key=lambda r: -r["started"])[:60]

    # -- 固定的几种操作 --
    acting = threading.Lock()

    def act(self, name, body):
        with self.acting, self.trees.open(body["tree"]) as (tree, database):  # 一次只处理一个，连点两下不会重复处理
            return self._act(name, body, tree, database)

    def _act(self, name, body, tree, database):
        if name == "cancel":
            database.execute("UPDATE runs SET cancel=1 WHERE id=? AND ended IS NULL", body["run"])
        elif name == "decide":
            rows = database.rows("SELECT * FROM requests WHERE id=? AND state='pending'", int(body["id"]))
            if not rows:
                raise KeyError("该请求已处理")
            approve = bool(body["approve"])
            hours = min(max(float(body.get("hours") or 0), 0), 24)
            if rows[0]["kind"] == "baseline":
                from . import baseline
                baseline.decide(tree, database, rows[0], approve, "用户（看板）", str(body.get("note", ""))[:300])
            else:
                changed = database.execute("UPDATE requests SET state=?, decided=?, decider='用户（看板）', note=?, payload=? WHERE id=? AND state='pending'",
                                           "approved" if approve else "denied", time.time(), str(body.get("note", ""))[:300],
                                           json.dumps({"until": time.time() + hours * 3600} if hours else {}), rows[0]["id"]).rowcount
                if not changed:
                    raise KeyError("该请求已处理")
                if approve:
                    self.spawn(tree, [rows[0]["case_id"]], "看板批准")
        elif name == "revert":
            from . import baseline
            rows = database.rows("SELECT * FROM requests WHERE id=? AND kind='baseline' AND state='approved'", int(body["id"]))
            if not rows:
                raise KeyError("该批准已撤销或不存在")
            baseline.revert(tree, database, rows[0], "用户（看板）")
        elif name == "rerun":
            cases = [r["case_id"] for r in database.rows("SELECT case_id FROM results WHERE run=?", body["run"])]
            wanted = [c for c in cases if c == body.get("case")] if body.get("case") else [
                r["case_id"] for r in database.rows("SELECT case_id FROM results WHERE run=? AND state IN ('failed','crashed','timeout','flaky')", body["run"])]
            if not wanted:
                raise KeyError("没有可重跑的用例")
            self.spawn(tree, wanted, "看板重跑")
        else:
            raise KeyError(name)
        return {"ok": True}

    @staticmethod
    def spawn(tree, cases, who):
        subprocess.Popen([sys.executable, os.path.join(tree, "Tests", "run.py"), *cases, "--initiator", who], cwd=tree, stdin=subprocess.DEVNULL,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, creationflags=0x8 | 0x200)

    def waiting_environment(self):
        """最近一次结果仍是“环境不满足”的用例，按工作树归类。"""
        result = {}
        for tree, database in self.trees.each():
            rows = database.rows("SELECT case_id, state, max(started) FROM results WHERE started>? AND state NOT IN ('queued','running') GROUP BY case_id", time.time() - 86400)
            cases = [r["case_id"] for r in rows if r["state"] == "environment"]
            if cases:
                result[tree] = cases
        return result

    def watch(self, server):
        """解锁并稳定数秒后补跑；长时间没人看、没有运行就退出。"""
        while True:
            time.sleep(2)
            usable = self.sensor.state["locked"] is False and self.sensor.state["display"] is not False
            self.unlocked_since = (self.unlocked_since or time.time()) if usable else None
            try:
                waiting = self.waiting_environment()
                if waiting and self.unlocked_since and time.time() - self.unlocked_since > 6:
                    for tree, cases in waiting.items():
                        self.spawn(tree, cases, "解锁后补跑")
                    time.sleep(20)
                busy = self.clients or waiting or any(
                    win32.process_alive(r["pid"], r["created"]) for _t, d in self.trees.each() for r in d.rows("SELECT pid, created FROM runs WHERE ended IS NULL"))
            except Exception:
                busy = True
            if busy:
                self.touched = time.time()
            elif time.time() - self.touched > IDLE_SECONDS:
                server.shutdown()
                return


class Handler(http.server.BaseHTTPRequestHandler):
    board = None
    token = secrets.token_urlsafe(24)
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def _reply(self, code, body, kind="application/json"):
        data = body if isinstance(body, bytes) else json.dumps(body, ensure_ascii=False).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", kind + ("; charset=utf-8" if kind.startswith(("text", "application")) else ""))
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("X-Frame-Options", "DENY")
        self.send_header("Content-Security-Policy", "default-src 'self'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; img-src 'self'; frame-ancestors 'none'")
        self.end_headers()
        self.wfile.write(data)

    def _trusted_host(self):
        """只认本机地址，挡住把外部域名解析到 127.0.0.1 的网页。"""
        port = self.server.server_address[1]
        return self.headers.get("Host") in ("127.0.0.1:%d" % port, "localhost:%d" % port)

    def do_GET(self):
        if not self._trusted_host():
            return self._reply(403, {"error": "拒绝的主机名"})
        url = urllib.parse.urlsplit(self.path)
        query = {k: v[0] for k, v in urllib.parse.parse_qs(url.query).items()}
        try:
            if url.path == "/api/ping":
                return self._reply(200, {"name": SIGNATURE, "pid": os.getpid(), "root": self.board.root, "version": VERSION})
            if url.path == "/":
                with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "dashboard.html"), encoding="utf-8") as page:
                    return self._reply(200, page.read().replace("__TOKEN__", self.token).encode("utf-8"), "text/html")
            if url.path == "/api/state":
                return self._reply(200, self.board.snapshot())
            if url.path == "/api/run":
                return self._reply(200, self.board.run_detail(query["tree"], query["id"]))
            if url.path == "/api/case":
                return self._reply(200, self.board.case_history(query["id"]))
            if url.path == "/file":
                return self._file(query["tree"], query["path"])
            if url.path == "/events":
                return self._events()
        except KeyError as error:
            return self._reply(404, {"error": "找不到 %s" % error})
        except (BrokenPipeError, ConnectionError):
            return None
        self._reply(404, {"error": "没有这个地址"})

    def _file(self, tree, path):
        root = self.board.trees.locate(tree)
        full = os.path.realpath(os.path.join(root, path))
        # 只允许测试产物与基准图目录，不能借此读取仓库里的其他文件。
        # 允许的目录自身若是指向别处的联接，解析后会跑到仓库外，同样排除。
        home = os.path.realpath(root) + os.sep
        allowed = [a for a in (os.path.realpath(os.path.join(root, *p)) for p in (("Build", "Tests"), ("Tests", "visual"))) if a.startswith(home)]
        kind = TYPES.get(os.path.splitext(full)[1].lower())
        if not kind or not any(full.startswith(a + os.sep) for a in allowed) or not os.path.isfile(full):
            raise KeyError(path)
        with open(full, "rb") as stream:
            self._reply(200, stream.read(), kind)

    def _events(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Connection", "close")
        self.end_headers()
        self.board.clients += 1
        last, sent = None, 0.0
        try:
            while True:
                signature = self.board.signature()
                if signature != last or time.time() - sent > 5:
                    self.wfile.write(b"data: " + json.dumps(self.board.snapshot(), ensure_ascii=False).encode("utf-8") + b"\n\n")
                    self.wfile.flush()
                    last, sent = signature, time.time()
                time.sleep(0.4)
        finally:
            self.board.clients -= 1

    def do_POST(self):
        port = self.server.server_address[1]
        origin = self.headers.get("Origin")
        # 三道检查：主机名、来源、页面里的一次性口令。其他网页拿不到口令，也发不出自定义头；浏览器提交必然带来源。
        # 这只能挡住网页。以同一用户身份运行的本机程序总能模仿浏览器，所以规范另行禁止 agent 直接调用这些接口。
        if not self._trusted_host() or (origin not in ("http://127.0.0.1:%d" % port, "http://localhost:%d" % port)) or \
                not secrets.compare_digest(self.headers.get("X-Inkeys-Token", ""), self.token):
            return self._reply(403, {"error": "拒绝的请求来源"})
        try:
            length = int(self.headers.get("Content-Length", 0))
            if length > 65536:
                return self._reply(413, {"error": "请求过大"})
            body = json.loads(self.rfile.read(length))
            self._reply(200, self.board.act(self.path.rsplit("/", 1)[-1], body))
        except (KeyError, ValueError, TypeError) as error:
            self._reply(400, {"error": str(error)})


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = False


def serve(root):
    server = None
    for port in PORTS:
        if ping(port):
            return 0  # 已有看板
        try:
            server = Server(("127.0.0.1", port), Handler)
            break
        except OSError:
            continue
    if server is None:
        return 1
    Handler.board = Board(root)
    threading.Thread(target=Handler.board.watch, args=(server,), daemon=True).start()
    server.serve_forever(poll_interval=0.5)
    return 0
