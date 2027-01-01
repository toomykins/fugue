#!/usr/bin/env python3
"""A stand-in for the SS14 account service, for tests on this machine only: accounts.py <port> [certificate with its key, for https].

The accounts are "fugue" and "careful" (which has a second factor), both with the password "not a real one".
ACCOUNTS_FILE may name a file with others, {"<name>": "<id>"}, read anew each time. ACCOUNTS_PASSWORD and ACCOUNTS_CODE
are another password and another second factor.
"""
import base64, datetime, hashlib, http.server, json, os, secrets, ssl, sys, urllib.parse

ACCOUNTS = {"fugue": "8f2c1f8e-3b1d-4c55-9a77-0123456789ab", "careful": "11223344-5566-7788-99aa-bbccddeeff00"}
PASSWORD = os.environ.get("ACCOUNTS_PASSWORD", "not a real one")
CODE = os.environ.get("ACCOUNTS_CODE", "123456")
tokens, joined = {}, {}


def accounts():
    if path := os.environ.get("ACCOUNTS_FILE"):
        with open(path) as f:
            return json.load(f)
    return ACCOUNTS


def expires(days):
    return (datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(days=days)).isoformat()


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def answer(self, status, body=None):
        data = b"" if body is None else json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        if status == 200 and len(data) > 20 and self.command == "POST":  # as a service behind a proxy may do
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            self.wfile.write(b"14\r\n" + data[:20] + b"\r\n%x\r\n" % len(data[20:]) + data[20:] + b"\r\n0\r\n\r\n")
        else:
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    def token(self, name, days):
        t = secrets.token_urlsafe(24)
        tokens[t] = name
        return t, expires(days)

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
        body = self.body()
        if self.path == "/api/auth/authenticate":
            name = body["username"]
            if name not in accounts() or body["password"] != PASSWORD:
                return self.answer(401, {"errors": ["Invalid login credentials"], "code": "InvalidCredentials"})
            if name == "careful" and body.get("tfaCode") != CODE:
                return self.answer(401, {"errors": [""], "code": "TfaInvalid" if body.get("tfaCode") else "TfaRequired"})
            t, end = self.token(name, 5)  # so near its end that it is renewed at once
            return self.answer(200, {"token": t, "username": name, "userId": accounts()[name], "expireTime": end})
        if self.path == "/api/auth/refresh":
            name = tokens.pop(body["token"], None)
            if not name:
                return self.answer(401)
            t, end = self.token(name, 30)
            return self.answer(200, {"expireTime": end, "newToken": t})
        if self.path == "/api/auth/logout":
            tokens.pop(body["token"], None)
            return self.answer(200)
        if self.path == "/api/session/join":
            scheme, _, t = self.headers.get("Authorization", "").partition(" ")
            if scheme != "SS14Auth" or t not in tokens:
                return self.answer(401)
            machine = body.get("hwid")
            joined[base64.b64decode(body["hash"], validate=True)] = tokens[t], machine and hashlib.sha256(machine.encode()).digest()
            return self.answer(204)
        self.answer(404)

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        if url.path != "/api/session/hasJoined":
            return self.answer(404)
        q = dict(urllib.parse.parse_qsl(url.query))
        name, machine = joined.pop(base64.urlsafe_b64decode(q["hash"] + "=" * (-len(q["hash"]) % 4)), (None, None))
        if not name or accounts()[name] != q["userId"]:
            return self.answer(200, {"isValid": False})
        self.answer(200, {"isValid": True, "userData": {"userName": name, "userId": q["userId"], "patronTier": None,
                                                       "createdTime": "2024-01-01T00:00:00+00:00"},
                          "connectionData": {"hwids": [base64.b64encode(machine).decode()] if machine else [], "trust": 1.0}})


server = http.server.ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), Handler)
if len(sys.argv) > 2:
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(sys.argv[2])
    server.socket = context.wrap_socket(server.socket, server_side=True)
server.serve_forever()
