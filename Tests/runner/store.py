"""事件库：每个工作树一份 Build/Tests/tests.db。看板与其他工作树只读它，不需要后台服务参与。"""
import json
import os
import sqlite3
import subprocess
import threading
import time

SCHEMA = """
CREATE TABLE IF NOT EXISTS runs(
  id TEXT PRIMARY KEY, started REAL, ended REAL, state TEXT, tree TEXT, branch TEXT, revision TEXT, dirty INTEGER,
  config TEXT, initiator TEXT, task TEXT, selection TEXT, total INTEGER, estimate REAL, pid INTEGER, created REAL,
  dir TEXT, note TEXT, cancel INTEGER DEFAULT 0, environment TEXT);
CREATE TABLE IF NOT EXISTS results(
  run TEXT, case_id TEXT, title TEXT, tags TEXT, state TEXT, started REAL, seconds REAL, attempt INTEGER, step TEXT,
  reason TEXT, detail TEXT, dir TEXT, memory REAL, cpu REAL, environment TEXT, checks INTEGER, PRIMARY KEY(run, case_id));
CREATE INDEX IF NOT EXISTS results_case ON results(case_id, started);
CREATE TABLE IF NOT EXISTS requests(
  id INTEGER PRIMARY KEY AUTOINCREMENT, kind TEXT, case_id TEXT, run TEXT, reason TEXT, requested REAL, requester TEXT,
  state TEXT DEFAULT 'pending', decided REAL, decider TEXT, note TEXT, payload TEXT);
"""
# 结果状态。只有 passed 算通过。
PASSED, FAILED, CRASHED, TIMEOUT, ENVIRONMENT, WAITING, FLAKY, SKIPPED = \
    "passed", "failed", "crashed", "timeout", "environment", "waiting", "flaky", "skipped"
LABELS = {PASSED: "通过", FAILED: "失败", CRASHED: "崩溃", TIMEOUT: "超时", ENVIRONMENT: "环境不满足",
          WAITING: "待审批", SKIPPED: "已跳过", FLAKY: "不稳定", "queued": "排队", "running": "运行中", "cancelled": "已取消"}
BAD = (FAILED, CRASHED, TIMEOUT, FLAKY)


def path_of(tree):
    return os.path.join(tree, "Build", "Tests", "tests.db")


class Store:
    def __init__(self, path, create=True):
        self.path = path
        self.lock = threading.RLock()
        if create:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            self.db = sqlite3.connect(path, timeout=30, check_same_thread=False, isolation_level=None)
            self.db.execute("PRAGMA journal_mode=WAL")
            self.db.execute("PRAGMA synchronous=NORMAL")
            self.db.executescript(SCHEMA)
        else:
            self.db = sqlite3.connect(path, timeout=5, check_same_thread=False, isolation_level=None)
        self.db.row_factory = sqlite3.Row

    def execute(self, sql, *values):
        with self.lock:
            return self.db.execute(sql, values)

    def rows(self, sql, *values):
        with self.lock:
            return [dict(r) for r in self.db.execute(sql, values)]

    def save(self, table, row):
        keys = list(row)
        self.execute("INSERT OR REPLACE INTO %s(%s) VALUES(%s)" % (table, ",".join(keys), ",".join("?" * len(keys))),
                     *[json.dumps(v, ensure_ascii=False) if isinstance(v, (dict, list, set, tuple)) else v for v in row.values()])

    def update(self, table, where, values, **changes):
        self.execute("UPDATE %s SET %s WHERE %s" % (table, ",".join(k + "=?" for k in changes), where),
                     *[json.dumps(v, ensure_ascii=False) if isinstance(v, (dict, list, set, tuple)) else v for v in changes.values()], *values)

    def close(self):
        with self.lock:
            self.db.close()

    def previous(self, config):
        """每个用例上一次有结论时的（状态, 原因），用来判断是不是同一个失败。"""
        return {row["case_id"]: (row["state"], row["reason"]) for row in self.rows(
            "SELECT case_id, results.state AS state, reason, max(results.started) FROM results JOIN runs ON results.run=runs.id"
            " WHERE results.state NOT IN ('queued', 'running', 'cancelled') AND results.started IS NOT NULL AND runs.config=? GROUP BY case_id", config)}

    def history(self, config):
        """每个用例最近五次通过的平均耗时、峰值内存、处理器占用（1 为一个核心满载），用于排序、分片和预估；不同构建配置各算各的。"""
        result = {}
        for row in self.rows("SELECT case_id, seconds, memory, cpu FROM (SELECT results.*, row_number() OVER (PARTITION BY case_id"
                             " ORDER BY results.started DESC) AS n FROM results JOIN runs ON results.run=runs.id WHERE results.state='passed' AND seconds IS NOT NULL AND runs.config=?) WHERE n<=5", config):
            result.setdefault(row["case_id"], []).append((row["seconds"], row["memory"] or 0, row["cpu"]))
        # 批量运行时整批的处理器时间算不到单个用例头上，没有数据的按满载处理。
        return {case: (sum(r[0] for r in rows) / len(rows), max(r[1] for r in rows),
                       sum(r[2] or r[0] for r in rows) / max(sum(r[0] for r in rows), 0.001)) for case, rows in result.items()}


def worktrees(tree):
    """同一仓库的全部工作树；看板据此发现其他 agent 的测试，不需要另外登记。"""
    try:
        text = subprocess.run(["git", "worktree", "list", "--porcelain"], cwd=tree, capture_output=True, text=True,
                              encoding="utf-8", timeout=20, creationflags=0x08000000).stdout
    except (OSError, subprocess.TimeoutExpired):
        return [tree]
    return [os.path.normpath(l[9:]) for l in text.splitlines() if l.startswith("worktree ")] or [tree]


def now():
    return time.time()
