"""画面基准图：登记差异、核对采用、撤销。

正常情况下由 agent 逐张看图后采用，必须写明理由；用户随时可以在看板查看、采用或撤销。重要程度（major、minor）只决定要看多仔细。
每次采用都把前后图片与理由留存，记录写进 Tests/visual/approvals.jsonl，随基准图一起提交。
"""
import hashlib
import json
import os
import shutil
import threading
import time

LIMIT_MEGABYTES = 20


def folder(root):
    return os.path.join(root, "Tests", "visual")


def digest(path):
    if not path or not os.path.exists(path):
        return ""
    with open(path, "rb") as stream:
        return hashlib.sha1(stream.read()).hexdigest()[:12]


def total_size(root):
    size = 0
    for base, _, names in os.walk(folder(root)):
        size += sum(os.path.getsize(os.path.join(base, n)) for n in names if n.endswith(".png"))
    return size / 1048576


_registering = threading.Lock()


def _discard(root, database, number):
    """作废一条没有决定过的请求，并删掉它的图片副本；同样的画面重新运行就能得到。"""
    database.update("requests", "id=?", (number,), state="superseded")
    shutil.rmtree(os.path.join(root, "Build", "Tests", "baselines", str(number)), ignore_errors=True)


def register(root, database, run, case, requester, visuals):
    """为缺少基准或不一致的画面登记请求。同一画面只保留最新的一条待批准请求；本次已经一致的旧请求随之作废。"""
    # 几个画面用例会在不同线程里同时结束；查旧、作废、写新必须一气呵成。
    with _registering:
        count, current = 0, {item["name"] for item in visuals}
        pending = {}
        for row in database.rows("SELECT id, case_id, payload FROM requests WHERE kind='baseline' AND state='pending'"):
            shown = json.loads(row["payload"])
            if row["case_id"] == case and shown["name"] not in current:
                _discard(root, database, row["id"])
            else:
                pending[shown["name"]] = (row["id"], shown)
        for item in visuals:
            actual = item.get("actual", "")
            if not actual or not os.path.exists(actual):
                continue
            if item["name"] in pending:
                number, shown = pending[item["name"]]
                if shown["importance"] == item.get("importance", "major") and digest(os.path.join(root, shown.get("actual", ""))) == digest(actual) \
                        and digest(os.path.join(root, shown["expected"]) if shown.get("expected") else "") == digest(item.get("expected", "")):
                    continue  # 画面没有新变化，沿用原请求，用户正在看的编号不失效
                _discard(root, database, number)
            payload = {"name": item["name"], "importance": item.get("importance", "major")}
            # 先占一个编号再复制图片；复制完才变成待批准，看板不会看到写了一半的请求。
            cursor = database.execute("INSERT INTO requests(kind, case_id, run, reason, requested, requester, state, payload) VALUES('baseline',?,?,?,?,?,'preparing',?)",
                                      case, run, "还没有基准图" if not item.get("different") else "尺寸变化" if item["different"] < 0 else "%d 个像素不同" % item["different"],
                                      time.time(), requester, json.dumps(payload, ensure_ascii=False))
            # 运行目录会随清理移走，图片另存一份，批准时仍能看到前后对照。
            target = os.path.join(root, "Build", "Tests", "baselines", str(cursor.lastrowid))
            os.makedirs(target, exist_ok=True)
            for key in ("expected", "actual", "diff"):
                source = item.get(key)
                if source and os.path.exists(source):
                    shutil.copyfile(source, os.path.join(target, key + ".png"))
                    payload[key] = os.path.relpath(os.path.join(target, key + ".png"), root)
            database.update("requests", "id=?", (cursor.lastrowid,), payload=payload, state="pending")
            count += 1
        return count


def retire(root, database, known):
    """用例改名或删除后，它留下的待批准请求不会再更新，直接作废。"""
    for row in database.rows("SELECT id, case_id FROM requests WHERE kind='baseline' AND state='pending'"):
        if row["case_id"] not in known:
            _discard(root, database, row["id"])


def _path(root, name):
    base = os.path.realpath(folder(root))
    path = os.path.realpath(os.path.join(base, *name.split("/")) + ".png")
    if not path.startswith(base + os.sep):
        raise ValueError("画面名不合法：" + name)
    return path


def _log(root, **entry):
    with open(os.path.join(folder(root), "approvals.jsonl"), "a", encoding="utf-8", newline="\n") as stream:
        stream.write(json.dumps(dict(time=time.strftime("%Y-%m-%d %H:%M:%S"), **entry), ensure_ascii=False) + "\n")


def decide(root, database, row, approve, decider, note):
    payload = json.loads(row["payload"]) if isinstance(row["payload"], str) else row["payload"]
    if approve:
        target, actual = _path(root, payload["name"]), os.path.join(root, payload["actual"])
        before = digest(target)
        if total_size(root) + os.path.getsize(actual) / 1048576 > LIMIT_MEGABYTES:
            raise ValueError("基准图总大小将超过 %d MB，请先减少画面或缩小尺寸" % LIMIT_MEGABYTES)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        shutil.copyfile(actual, target)
        _log(root, action="approve", name=payload["name"], importance=payload["importance"], decider=decider, note=note, before=before, after=digest(target))
    database.update("requests", "id=?", (row["id"],), state="approved" if approve else "denied", decided=time.time(), decider=decider, note=note)


def revert(root, database, row, decider):
    """撤销一次批准：换回批准前的基准图；批准前没有基准图则删除。"""
    payload = json.loads(row["payload"]) if isinstance(row["payload"], str) else row["payload"]
    target = _path(root, payload["name"])
    before = digest(target)
    if before != digest(os.path.join(root, payload["actual"])):
        raise ValueError("「%s」在这次批准之后又变过，撤销会覆盖更新的基准图。请从最近一次批准开始撤销。" % payload["name"])
    if payload.get("expected"):
        shutil.copyfile(os.path.join(root, payload["expected"]), target)
    elif os.path.exists(target):
        os.remove(target)
    _log(root, action="revert", name=payload["name"], importance=payload["importance"], decider=decider, note="撤销编号 %d 的批准" % row["id"], before=before, after=digest(target))
    database.update("requests", "id=?", (row["id"],), state="reverted", decided=time.time(), decider=decider)


def show(root, database, echo):
    rows = database.rows("SELECT * FROM requests WHERE kind='baseline' AND state='pending' ORDER BY id")
    for row in rows:
        payload = json.loads(row["payload"])
        echo("#%d [%s] %s：%s（%s）" % (row["id"], payload["importance"], payload["name"], row["reason"], row["case_id"]))
        for key, label in (("expected", "基准"), ("actual", "实际"), ("diff", "差异")):
            if payload.get(key):
                echo("    %s %s" % (label, payload[key].replace("\\", "/")))
    echo("待核对 %d 张。基准图共 %.1f MB，上限 %d MB。逐张看过图片后用 --accept-baseline 采用。" % (len(rows), total_size(root), LIMIT_MEGABYTES))
    return 0


def _matching(database, wanted):
    words = [w.strip() for w in wanted.split(",") if w.strip()]
    chosen = []
    for row in database.rows("SELECT * FROM requests WHERE kind='baseline' AND state='pending' ORDER BY id"):
        payload = json.loads(row["payload"])
        if any(w in ("all", str(row["id"]), payload["name"]) or w == "minor" == payload["importance"] or (w.endswith("*") and payload["name"].startswith(w[:-1])) for w in words):
            chosen.append(row)
    return chosen


def ask(database, wanted, note, echo):
    """agent 拿不准时请用户看：看板的“审批”出现未读标识，并显示这段说明。"""
    if not note.strip():
        echo("请用户看画面时必须用 --note 写明哪里拿不准。")
        return 2
    chosen = _matching(database, wanted)
    for row in chosen:
        database.update("requests", "id=? AND state='pending'", (row["id"],), payload=dict(json.loads(row["payload"]), asked=note.strip()))
        echo("已请用户查看：" + json.loads(row["payload"])["name"])
    if not chosen:
        echo("没有匹配的待核对画面。用 --baselines 查看。")
    return 0 if chosen else 2


def accept(root, database, wanted, note, who, echo):
    """采用新画面。wanted 用逗号分隔，可以是编号、画面名、以 * 结尾的前缀，或 minor（全部次要）、all（全部）。"""
    if not note.strip():
        echo("采用新画面必须用 --note 写明为什么它是正确的。")
        return 2
    chosen = _matching(database, wanted)
    for row in chosen:
        decide(root, database, row, True, who, note)
        echo("已采用：" + json.loads(row["payload"])["name"])
    if not chosen:
        echo("没有匹配的待核对画面。用 --baselines 查看。")
    return 0 if chosen else 2
