"""Minimal EL3D-5 printer simulator for testing the network driver (no real printer needed).

  python fake_el3d5.py --port 18080 --out <dir> [--printing] [--other-controller]

Implements: /info /status /login /logout /api/space /api/upload/start /api/files/internal
/api/files /api/delete /api/print/start. It validates the same things the real firmware is
observed to care about (api key on every call, metadata in headers, md5 of the whole file) and
exits with a log line per request so a test can assert on the sequence.
"""
import argparse
import hashlib
import json
import os
import re
import sys
import threading
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

STATE = {"key": None, "client": None, "uploads": {}, "printing": False, "log": [], "started": None}
LOCK = threading.Lock()


def log(msg):
    STATE["log"].append(msg)
    print(msg, flush=True)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def _send(self, code, obj):
        data = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)

    def _auth(self):
        k = self.headers.get("x-api-key")
        if not k or k != STATE["key"]:
            self._send(401, {"success": False, "msg": "unauthorized"})
            return False
        return True

    def _body(self):
        n = int(self.headers.get("Content-Length") or 0)
        return self.rfile.read(n) if n else b""

    def do_GET(self):
        p = self.path.split("?")[0]
        if p == "/info":
            self._send(200, {"name": "Fake Jupiter 2", "sn": "FAKE0001", "id": "fake-1"})
        elif p == "/status":
            busy = STATE["printing"]
            self._send(200, {"status": {"CurrentStatus": 1 if busy else 0, "PreviousStatus": 0,
                                         "PrintInfo": {"Status": 3 if busy else 0, "CurrentLayer": 12 if busy else 0,
                                                       "TotalLayer": 400 if busy else 0, "Filename": "busy.goo" if busy else ""}}})
        elif p == "/login":
            with LOCK:
                if STATE["key"] and ARGS.other_controller:
                    self._send(400, {"code": 400, "msg": "IP already bound by 10.0.0.9"})
                    return
                STATE["key"] = uuid.uuid4().hex
                STATE["client"] = self.headers.get("X-Client-IP")
            log("login client=%s" % STATE["client"])
            self._send(200, {"code": 200, "api_key": STATE["key"]})
        elif p == "/api/space":
            if self._auth():
                self._send(200, {"success": True, "space": 10 * 1024 ** 3})
        elif p == "/api/upload/start":
            if self._auth():
                log("upload/start")
                self._send(200, {"success": not STATE["printing"]})
        else:
            self._send(404, {"success": False})

    def do_POST(self):
        p = self.path
        body = self._body()
        if p == "/logout":
            if self._auth():
                log("logout")
                STATE["key"] = None
                self._send(200, {"code": 200, "msg": "ok"})
        elif p == "/api/files/internal":
            if not self._auth():
                return
            h = self.headers
            need = ["file_md5", "file_size", "chunk_size", "file_name", "chunk_index", "total_chunks"]
            miss = [k for k in need if h.get(k) is None]
            if miss:
                self._send(400, {"success": False, "msg": "missing headers %s" % miss})
                return
            m = re.search(rb"\r\n\r\n(.*)\r\n--[^\r\n]+--\r\n$", body, re.S)
            chunk = m.group(1) if m else b""
            if len(chunk) != int(h["chunk_size"]):
                self._send(400, {"success": False, "msg": "chunk_size mismatch"})
                return
            name = os.path.basename(h["file_name"])
            u = STATE["uploads"].setdefault(name, {"parts": {}})
            u["parts"][int(h["chunk_index"])] = chunk
            log("chunk %s/%s %d bytes" % (h["chunk_index"], h["total_chunks"], len(chunk)))
            if len(u["parts"]) == int(h["total_chunks"]):
                data = b"".join(u["parts"][i] for i in sorted(u["parts"]))
                if len(data) != int(h["file_size"]) or hashlib.md5(data).hexdigest() != h["file_md5"]:
                    self._send(400, {"success": False, "msg": "md5 mismatch"})
                    log("upload FAILED md5")
                    return
                with open(os.path.join(ARGS.out, name), "wb") as f:
                    f.write(data)
                log("upload complete %s md5 ok" % name)
                self._send(200, {"Upload complete": True})
            else:
                self._send(200, {"success": True})
        elif p == "/api/print/start":
            if not self._auth():
                return
            j = json.loads(body.decode() or "{}")
            STATE["started"] = j
            log("print/start %s" % json.dumps(j))
            self._send(200, {"success": True, "message": "Print started"})
        elif p == "/api/files":
            if self._auth():
                self._send(200, {"success": True, "files": [{"type": "file", "name": n} for n in os.listdir(ARGS.out)]})
        else:
            self._send(404, {"success": False})


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=18080)
    ap.add_argument("--out", required=True)
    ap.add_argument("--printing", action="store_true")
    ap.add_argument("--other-controller", action="store_true")
    ARGS = ap.parse_args()
    os.makedirs(ARGS.out, exist_ok=True)
    STATE["printing"] = ARGS.printing
    if ARGS.other_controller:
        STATE["key"] = "0" * 32
    srv = ThreadingHTTPServer(("127.0.0.1", ARGS.port), Handler)
    print("fake printer on 127.0.0.1:%d" % ARGS.port, flush=True)
    srv.serve_forever()
