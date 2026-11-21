import socket, os, base64, hashlib, json, struct, sys, time
# 最小 obs-websocket v5 客户端（标准库）：python -I obsws.py PORT PASSWORD Request [Request ...]
# 例：GetStats StartRecord StopRecord GetRecordStatus GetVersion
class OBS:
    def __init__(self, port, password):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=10)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall((f"GET / HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: obswebsocket.json\r\n\r\n").encode())
        buf = b""
        while b"\r\n\r\n" not in buf: buf += self.s.recv(4096)
        if b" 101 " not in buf.split(b"\r\n")[0]: raise RuntimeError(buf[:200])
        self.rest = buf.split(b"\r\n\r\n", 1)[1]
        hello = self.recv()
        ident = {"rpcVersion": 1}
        auth = hello["d"].get("authentication")
        if auth:
            secret = base64.b64encode(hashlib.sha256((password + auth["salt"]).encode()).digest()).decode()
            ident["authentication"] = base64.b64encode(hashlib.sha256((secret + auth["challenge"]).encode()).digest()).decode()
        self.send({"op": 1, "d": ident})
        while True:
            m = self.recv()
            if m["op"] == 2: break
        self.n = 0
    def _read(self, n):
        while len(self.rest) < n: self.rest += self.s.recv(65536)
        out, self.rest = self.rest[:n], self.rest[n:]; return out
    def recv(self):
        while True:
            b1, b2 = self._read(2); ln = b2 & 0x7F
            if ln == 126: ln = struct.unpack(">H", self._read(2))[0]
            elif ln == 127: ln = struct.unpack(">Q", self._read(8))[0]
            data = self._read(ln)
            if (b1 & 0x0F) == 1: return json.loads(data.decode())
    def send(self, obj):
        data = json.dumps(obj).encode(); mask = os.urandom(4)
        hdr = bytes([0x81]) + (bytes([0x80 | len(data)]) if len(data) < 126 else bytes([0x80 | 126]) + struct.pack(">H", len(data)))
        self.s.sendall(hdr + mask + bytes(c ^ mask[i % 4] for i, c in enumerate(data)))
    def request(self, rtype, data=None):
        self.n += 1; rid = str(self.n)
        self.send({"op": 6, "d": {"requestType": rtype, "requestId": rid, "requestData": data or {}}})
        while True:
            m = self.recv()
            if m["op"] == 7 and m["d"]["requestId"] == rid: return m["d"]
if __name__ == "__main__":
    o = OBS(int(sys.argv[1]), sys.argv[2])
    for r in sys.argv[3:]:
        print(json.dumps({r: o.request(r)}, ensure_ascii=False))
