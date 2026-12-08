#!/usr/bin/env python3
"""Tests for web-bridge (modules/web). Usage: web_bridge_test.py <web-bridge> <web-dir>

The SIP client is a stand-in shell script: it prints REGISTERED and a DEVICE line,
then answers every command line with "ECHO <line>".
"""
import base64
import http.client
import http.server
import os
import re
import signal
import subprocess
import sys
import tempfile
import threading
import time

BRIDGE, WEBDIR = sys.argv[1], sys.argv[2]
failures = 0
POST = {"X-Softphone": "1"}


def check(ok, what):
    global failures
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        failures += 1


def start(extra=(), script=None, env=None, peers_file=True):
    d = tempfile.mkdtemp()
    fake = os.path.join(d, "client.sh")
    with open(fake, "w") as f:
        f.write(script or """#!/bin/sh
echo REGISTERED
echo "DEVICE secret-list-password sip-password Kitchen"
while IFS= read -r line; do
  [ "$line" = QUIT ] && exit 0
  echo "ECHO $line"
done
""")
    os.chmod(fake, 0o755)
    peers = os.path.join(d, "peers.txt")
    with open(peers, "w") as f:
        f.write("sip:alice@example.org alice\nsip:bob@example.org bob\n")
    p = subprocess.Popen([BRIDGE, "-p", "0", "-d", WEBDIR, *(["-P", peers] if peers_file else []), *extra, "--", fake],
                         stderr=subprocess.PIPE, text=True, env={**os.environ, **(env or {})})
    port = None
    for _ in range(100):
        line = p.stderr.readline()
        m = re.search(r"listening on \S+:(\d+)", line)
        if m:
            port = int(m.group(1))
            break
    assert port, "the bridge did not start"
    return p, port


def req(port, method, path, body=None, headers=None, host=None):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    h = {"Host": host or f"localhost:{port}"}
    h.update(headers or {})
    c.request(method, path, body=body, headers=h)
    r = c.getresponse()
    data = r.read()
    c.close()
    return r.status, r.getheader("Content-Type"), data


def events(port, headers=None):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    h = {"Host": f"localhost:{port}"}
    h.update(headers or {})
    c.request("GET", "/events", headers=h)
    return c, c.getresponse()


def next_data(resp, want=None, tries=20):
    for _ in range(tries):
        line = resp.fp.readline().decode()
        if line.startswith("data: "):
            text = line[6:].rstrip("\n")
            if want is None or text == want:
                return text
    return None


# ---- basics
p, port = start()
st, ctype, page = req(port, "GET", "/")
check(st == 200 and "text/html" in ctype and b"<title>Softphone</title>" in page, "GET / serves the page")
st, _, body = req(port, "GET", "/peers")
check(st == 200 and b"sip:alice@example.org alice" in body, "GET /peers serves the peers file")
check(req(port, "GET", "/nothing")[0] == 404, "an unknown path is 404")
check(req(port, "PUT", "/command", "HANGUP", POST)[0] in (405, 501), "other methods are not served")

c, r = events(port)
check(r.status == 200 and "text/event-stream" in r.getheader("Content-Type"), "GET /events is an event stream")
check(next_data(r, "REGISTERED") == "REGISTERED", "events: REGISTERED arrives")

# a command goes to the client, its answer comes back
st, _, _ = req(port, "POST", "/command", "CALL sip:alice@example.org", POST)
check(st == 204, "POST /command is accepted")
check(next_data(r, "ECHO CALL sip:alice@example.org") is not None, "the client got the command and its answer came back")
req(port, "POST", "/command", "ACCOUNT bob some password", POST)
check(next_data(r, "ECHO ACCOUNT bob some password") is not None, "ACCOUNT passes (spaces kept)")

# what must not pass
check(req(port, "POST", "/command", "CALL sip:x@y\nQUIT", POST)[0] == 400, "a newline in a command is refused")
check(req(port, "POST", "/command", "QUIT", POST)[0] == 400, "QUIT is not allowed from the browser")
check(req(port, "POST", "/command", "ENROL a b c d", POST)[0] == 400, "ENROL is not allowed (spike)")
check(req(port, "POST", "/command", "CALL", POST)[0] == 400, "CALL without an address is refused")
check(req(port, "POST", "/command", "x" * 2000, POST)[0] in (400, 413), "a long body is refused")
check(req(port, "POST", "/command", "HANGUP")[0] == 403, "no X-Softphone header: refused")
check(req(port, "POST", "/command", "HANGUP", {**POST, "Origin": "http://evil.example"})[0] == 403, "another site's Origin: refused")
check(req(port, "POST", "/command", "HANGUP", POST, host="evil.example")[0] == 403, "a foreign Host name: refused")
check(req(port, "GET", "/peers", host="evil.example")[0] == 403, "a foreign Host name is refused for GET too")

# the login line is never shown, also to a browser that connects later
c2, r2 = events(port)
lines = []
for _ in range(4):
    t = next_data(r2, tries=2)
    if t:
        lines.append(t)
check(all("DEVICE" not in l and "secret" not in l for l in lines), "DEVICE lines are not forwarded")
check("REGISTERED" in lines, "a late browser gets the last status")
c.close(); c2.close()
p.send_signal(signal.SIGTERM)
check(p.wait(timeout=10) == 0, "SIGTERM ends the bridge and the client cleanly")

# ---- token
p, port = start(["-t", "s3cret"])
check(req(port, "GET", "/")[0] == 200, "token: the page needs none")
check(req(port, "GET", "/peers")[0] == 401, "token: /peers without it is refused")
check(req(port, "GET", "/peers", headers={"X-Token": "wrong"})[0] == 401, "token: a wrong one is refused")
check(req(port, "GET", "/peers", headers={"X-Token": "s3cret"})[0] == 200, "token: the right one works")
check(req(port, "POST", "/command", "HANGUP", POST)[0] == 401, "token: /command without it is refused")
p.send_signal(signal.SIGTERM); p.wait(timeout=10)

# ---- a non-local address needs a token
q = subprocess.run([BRIDGE, "-b", "0.0.0.0", "-p", "0", "--", "/bin/true"], capture_output=True, text=True,
                   env={k: v for k, v in os.environ.items() if k != "WEB_BRIDGE_TOKEN"}, timeout=10)
check(q.returncode == 2 and "needs a token" in q.stderr, "a non-local address without a token is refused")

# ---- the peer list from the server (plain HTTP stands in for HTTPS)
SERIAL = "10000000abcd1234"
LIST = ("# the directory\n"
        "sip:alice@example.org alice\n"
        "sip:bob@example.org bob\n"
        f"sip:{SERIAL}@example.org Kitchen\n"
        "not a peer line\n")


class Server:
    def __init__(self, port=0):
        self.status, self.body, self.seen = 200, LIST, []
        outer = self

        class H(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                outer.seen.append((self.path, self.headers.get("Authorization")))
                data = outer.body.encode()
                self.send_response(outer.status)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def log_message(self, *a):
                pass

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", port), H)
        self.port = self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def stop(self):
        self.httpd.shutdown()
        self.httpd.server_close()


def peers(port, want_status, want_text=None, tries=80):
    """Poll /peers until X-Peers-Status is want_status (and the body holds want_text).
    Returns (http status, body) of the last answer."""
    code, text = None, ""
    for _ in range(tries):
        c = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
        c.request("GET", "/peers", headers={"Host": f"localhost:{port}"})
        r = c.getresponse()
        code, text, got = r.status, r.read().decode(), r.getheader("X-Peers-Status")
        c.close()
        if got == want_status and (want_text is None or want_text in text):
            return code, text
        time.sleep(0.1)
    return None, text


srv = Server()
url = f"http://127.0.0.1:{srv.port}/device/peers.txt"
p, port = start(["-S", url, "-n", SERIAL, "-r", "1"], peers_file=False)
code, text = peers(port, "ok", "alice")
check(code == 200 and "sip:alice@example.org alice" in text and "sip:bob@example.org bob" in text,
      "server list: /peers serves the server's list")
check(SERIAL not in text, "server list: the device's own entry is left out")
check("not a peer line" not in text and "# the directory" not in text, "server list: only sip: lines are kept")
want = "Basic " + base64.b64encode(f"{SERIAL}:secret-list-password".encode()).decode()
check(bool(srv.seen) and srv.seen[0] == ("/device/peers.txt", want), "server list: asked with the serial and the list password")
check("secret" not in text, "server list: the list password is not in /peers")
c, r = events(port)
c.sock.settimeout(1.5)
seen = [next_data(r, tries=3)]
try:
    seen.append(next_data(r, tries=3))  # nothing more is sent: this times out
except TimeoutError:
    pass
check("REGISTERED" in seen and all(l is None or "secret" not in l for l in seen),
      "server list: the list password is not in /events")
c.close()

srv.body = "sip:carol@example.org carol\n"
code, text = peers(port, "ok", "carol")
check(code == 200 and "alice" not in text, "server list: it is refreshed")
srv.status = 401
code, text = peers(port, "refused")
check(code == 200 and "carol" in text, "a wrong login: status refused, the last list is kept")
srv.status = 500
code, text = peers(port, "bad")
check(code == 200 and "carol" in text, "a server error: status bad, the last list is kept")
srv.status = 200
code, text = peers(port, "ok")
check(code == 200, "the server is right again: status ok")
old_port = srv.port
srv.stop()
code, text = peers(port, "unreachable")
check(code == 200 and "carol" in text, "an offline server: status unreachable, the last list is kept")
srv = Server(old_port)
code, text = peers(port, "ok", "alice")
check(code == 200 and "alice" in text, "the server is back: the list recovers")
p.send_signal(signal.SIGTERM)
check(p.wait(timeout=10) == 0, "server list: SIGTERM ends the bridge cleanly")
srv.stop()

# no login yet: nothing is asked, the status says so
srv = Server()
p, port = start(["-S", f"http://127.0.0.1:{srv.port}/device/peers.txt", "-n", SERIAL, "-r", "1"], peers_file=False,
                script="#!/bin/sh\necho REGISTERED\nsleep 30\n")
code, text = peers(port, "no-login")
time.sleep(1.5)
check(code == 200 and text == "" and not srv.seen, "no login yet: status no-login, the server is not asked")
p.send_signal(signal.SIGTERM); p.wait(timeout=10)
srv.stop()

# a server that is not there at the start
p, port = start(["-S", "http://127.0.0.1:1/device/peers.txt", "-n", SERIAL, "-r", "1"], peers_file=False)
code, text = peers(port, "unreachable")
check(code == 200 and text == "", "a server that never answered: status unreachable, empty list")
p.send_signal(signal.SIGTERM); p.wait(timeout=10)

# ---- the client ends: the bridge ends too
p, port = start(script="#!/bin/sh\necho REGISTERED\nsleep 1\nexit 3\n")
check(p.wait(timeout=10) != 0, "the bridge ends with the client (and says it failed)")

# ---- the client is slow to stop: the bridge still ends
p, port = start(script="#!/bin/sh\ntrap '' TERM\necho REGISTERED\nwhile :; do sleep 1; done\n")
time.sleep(0.5)
p.send_signal(signal.SIGTERM)
t0 = time.time()
code = p.wait(timeout=20)
check(time.time() - t0 < 15, "a client that ignores SIGTERM is killed after the grace period")

print("failures:", failures)
sys.exit(1 if failures else 0)
