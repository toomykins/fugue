#!/usr/bin/env python3
"""A stand-in for the SS14 hub, for tests on this machine only: hub.py <port> [seconds an announcement holds].

A server announces its address; the hub asks it for /status and /info and lists it until the announcement is too old.
GET /api/servers is what the launcher's server list reads.
"""
import http.server, json, sys, threading, time, urllib.error, urllib.parse, urllib.request

HOLDS = float(sys.argv[2]) if len(sys.argv) > 2 else 180
MOST = 100_000  # bytes of an answer
listed, lock = {}, threading.Lock()


def ask(address, path):
    url = urllib.parse.urlsplit(address)
    scheme, port = {"ss14": ("http", 1212), "ss14s": ("https", 443)}[url.scheme]
    where = f"{scheme}://{url.netloc if url.port else f'{url.netloc}:{port}'}{url.path.rstrip('/')}/{path}"
    with urllib.request.urlopen(where, timeout=5) as r:
        text = r.read(MOST + 1)
    if len(text) > MOST:
        raise ValueError("too long")
    return json.loads(text)


def current():
    with lock:
        for address in [a for a, e in listed.items() if e["until"] < time.monotonic()]:
            del listed[address]
        return dict(listed)


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def answer(self, status, body):
        data = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def body(self):
        if self.headers.get("Transfer-Encoding") != "chunked":
            return json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        data = b""
        while size := int(self.rfile.readline(), 16):
            data += self.rfile.read(size)
            self.rfile.readline()
        self.rfile.readline()
        return json.loads(data)

    def do_POST(self):
        if self.path != "/api/servers/advertise":
            return self.answer(404, "no such page")
        address = self.body()["address"]
        url = urllib.parse.urlsplit(address)
        if url.scheme not in ("ss14", "ss14s") or not url.hostname:
            return self.answer(400, "Address is not a valid ss14:// or ss14s:// URI")
        try:
            status, info = ask(address, "status"), ask(address, "info")
            if not isinstance(status["name"], str) or not status["name"] or not isinstance(status["players"], int):
                raise ValueError("no name or number of players")
        except (OSError, ValueError, KeyError) as e:
            return self.answer(422, f"Unable to contact status address: {e}")
        with lock:
            listed[address] = {"status": status, "info": info, "until": time.monotonic() + HOLDS}
        self.answer(200, None)

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        servers = current()
        if url.path == "/api/servers":
            return self.answer(200, [{"address": a, "statusData": e["status"]} for a, e in servers.items()])
        if url.path == "/api/servers/info":
            address = dict(urllib.parse.parse_qsl(url.query)).get("url")
            if address in servers:
                return self.answer(200, servers[address]["info"])
        self.answer(404, "no such page")


http.server.ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), Handler).serve_forever()
