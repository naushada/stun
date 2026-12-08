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

# ---- incoming calls (8b): the stand-in client rings a second after it starts
RINGER = """#!/bin/sh
echo REGISTERED
sleep 1
echo "INCOMING sip:carol@example.org Carol Smith"
case "$MISS" in yes) sleep 1; echo "ENDED not answered";; esac
while IFS= read -r line; do
  [ "$line" = QUIT ] && exit 0
  case "$line" in
    ANSWER) echo CONNECTED;;
    DECLINE) echo "ENDED declined";;
    HANGUP) echo "ENDED hung up";;
    *) echo "ECHO $line";;
  esac
done
"""
p, port = start(script=RINGER)
c, r = events(port)
check(next_data(r, "REGISTERED") is not None, "incoming: the client is registered")
check(next_data(r, "INCOMING sip:carol@example.org Carol Smith") is not None, "incoming: INCOMING reaches the browser")
c3, r3 = events(port)  # a browser that connects while it rings
late = [next_data(r3, tries=3) for _ in range(2)]
check("INCOMING sip:carol@example.org Carol Smith" in late and "REGISTERED" not in late, "incoming: a late browser is told who is calling")
c3.close()
check(req(port, "POST", "/command", "ANSWER now", POST)[0] == 400, "incoming: ANSWER takes no argument")
check(req(port, "POST", "/command", "DECLINE x", POST)[0] == 400, "incoming: DECLINE takes no argument")
check(req(port, "POST", "/command", "ANSWER")[0] == 403, "incoming: ANSWER needs the X-Softphone header")
check(req(port, "POST", "/command", "ANSWER", POST)[0] == 204, "incoming: ANSWER is accepted")
check(next_data(r, "CONNECTED") is not None, "incoming: the call is up after ANSWER")
c4, r4 = events(port)
late = [next_data(r4, tries=3) for _ in range(2)]
check("CONNECTED" in late and not any(l and l.startswith("INCOMING") for l in late), "incoming: after answering, a late browser sees the call, not the ring")
c4.close()
check(req(port, "POST", "/command", "HANGUP", POST)[0] == 204, "incoming: HANGUP ends the call")
check(next_data(r, "ENDED hung up") is not None, "incoming: ENDED arrives")
c.close()
p.send_signal(signal.SIGTERM); p.wait(timeout=10)

p, port = start(script=RINGER)
c, r = events(port)
check(next_data(r, "INCOMING sip:carol@example.org Carol Smith") is not None, "decline: rings")
check(req(port, "POST", "/command", "DECLINE", POST)[0] == 204, "decline: DECLINE is accepted")
check(next_data(r, "ENDED declined") is not None, "decline: ENDED declined arrives")
c.close()
p.send_signal(signal.SIGTERM); p.wait(timeout=10)

p, port = start(script=RINGER, env={"MISS": "yes"})
c, r = events(port)
check(next_data(r, "INCOMING sip:carol@example.org Carol Smith") is not None, "missed: rings")
check(next_data(r, "ENDED not answered") is not None, "missed: ENDED not answered arrives")
c5, r5 = events(port)
late = [next_data(r5, tries=3) for _ in range(2)]
check("ENDED not answered" in late and not any(l and l.startswith("INCOMING") for l in late), "missed: a late browser does not see a call that is over")
c5.close(); c.close()
p.send_signal(signal.SIGTERM); p.wait(timeout=10)

# the page: names come out as text, and the keys are wired
page = open(os.path.join(WEBDIR, "index.html"), "rb").read()
check(b'"INCOMING"' in page and b'send("ANSWER")' in page and b'send("DECLINE")' in page, "page: Accept and Decline send ANSWER and DECLINE")
check(b'e.key === "Escape"' in page, "page: Escape declines")
check(b"innerHTML" not in page, "page: nothing is put in as markup")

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

# ---- enrolment: the page gives the code, the bridge does the rest
import json


class EnrolServer:
    """POST /enrol and /confirm, and GET /device/peers.txt, like server/enrol and the Caddy in front of it."""

    def __init__(self):
        self.enrol_status, self.confirm_status, self.posts, self.gets = 200, 200, [], []
        outer = self

        class H(http.server.BaseHTTPRequestHandler):
            def reply(self, status, body=b"", extra=None):
                self.send_response(status)
                self.send_header("Content-Length", str(len(body)))
                for k, v in (extra or {}).items():
                    self.send_header(k, v)
                self.end_headers()
                self.wfile.write(body)

            def do_POST(self):
                body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                outer.posts.append((self.path, self.headers.get("Content-Type"), body))
                if self.path == "/enrol":
                    if outer.enrol_status != 200:
                        return self.reply(outer.enrol_status, b"", {"Retry-After": "7"})
                    return self.reply(200, json.dumps({
                        "name": "Kitchen", "sip_username": SERIAL, "sip_password": "sippassword1",
                        "list_user": SERIAL, "list_password": "listpassword1"}).encode())
                if self.path == "/confirm":
                    return self.reply(outer.confirm_status)
                self.reply(404)

            def do_GET(self):
                outer.gets.append((self.path, self.headers.get("Authorization")))
                self.reply(200, LIST.encode())

            def log_message(self, *a):
                pass

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.port = self.httpd.server_address[1]
        self.url = f"http://127.0.0.1:{self.port}"
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def stop(self):
        self.httpd.shutdown()
        self.httpd.server_close()


FAKE_CLIENT = """#!/bin/sh
echo NEED_ACCOUNT
while IFS= read -r line; do
  echo "$line" >> "$LOG"
  case "$line" in
    ENROL*) echo REGISTERED; echo "DEVICE listpassword1 sippassword1 Kitchen" ;;
    CONFIRMED) echo "DEVICE listpassword1 - Kitchen" ;;
    QUIT) exit 0 ;;
  esac
done
"""


def command(port, text):
    return req(port, "POST", "/enrol", text, POST)[0]


def wait_for(path, text, tries=100):
    for _ in range(tries):
        try:
            if text in open(path).read():
                return True
        except FileNotFoundError:
            pass
        time.sleep(0.1)
    return False


es = EnrolServer()
log = os.path.join(tempfile.mkdtemp(), "client.log")
p, port = start(["-E", es.url, "-n", SERIAL, "-r", "1"], script=FAKE_CLIENT, env={"LOG": log}, peers_file=False)
c, r = events(port)
check(next_data(r, "NEED_CODE") == "NEED_CODE", "enrolment: the page is told to ask for a code (not for a login)")
check(command(port, "nonsense") == 400, "enrolment: a code of the wrong form is refused")
check(command(port, "kmwfzrtqbn\nQUIT") == 400, "enrolment: a newline in the code is refused")
check(req(port, "POST", "/enrol", "kmwfzrtqbn")[0] == 403, "enrolment: no X-Softphone header: refused")
check(command(port, "kmwfzrtqbn") == 204, "enrolment: a good code is accepted")
check(next_data(r, "ENROLLING") == "ENROLLING", "enrolment: the page is told it is working")
check(wait_for(log, "CONFIRMED"), "enrolment: the client is told CONFIRMED at the end")
text = open(log).read()
check(f"ENROL {SERIAL} sippassword1 listpassword1 Kitchen" in text, "enrolment: the client got ENROL with the logins")
check(es.posts[0] == ("/enrol", "application/json", {"serial": SERIAL, "code": "kmwfzrtqbn"}), "enrolment: /enrol got the serial and the code as JSON")
check(es.posts[1] == ("/confirm", "application/json", {"serial": SERIAL, "sip_password": "sippassword1"}), "enrolment: /confirm got the SIP password")
check(command(port, "kmwfzrtqbn") == 409, "enrolment: a code when none is asked for: 409")
check(req(port, "POST", "/command", "ENROL a b c d", POST)[0] == 400, "enrolment: the browser still cannot send ENROL")
code, text = peers(port, "ok", "alice")
want = "Basic " + base64.b64encode(f"{SERIAL}:listpassword1".encode()).decode()
check(code == 200 and es.gets and es.gets[-1] == ("/device/peers.txt", want), "enrolment: the list comes from the same server with the new list login")
seen = []
c.sock.settimeout(1.5)
try:
    for _ in range(20):
        t = next_data(r, tries=1)
        if t:
            seen.append(t)
except (TimeoutError, OSError):
    pass
check(any(l == "REGISTERED" for l in seen) and all(
    "sippassword1" not in l and "listpassword1" not in l and "kmwfzrtqbn" not in l for l in seen),
    "enrolment: the browser sees REGISTERED, and no code or password")
c.close()
p.send_signal(signal.SIGTERM); p.wait(timeout=10)

# a refused code: the page asks again at once
es.enrol_status = 403
log = os.path.join(tempfile.mkdtemp(), "client.log")
p, port = start(["-E", es.url, "-n", SERIAL, "-r", "1"], script=FAKE_CLIENT, env={"LOG": log}, peers_file=False)
c, r = events(port)
next_data(r, "NEED_CODE")
command(port, "kmwfzrtqbn")
check(next_data(r, "NEED_CODE Code not accepted") is not None, "enrolment: a refused code: the page asks again, with the reason")
check(not os.path.exists(log), "enrolment: nothing was sent to the client")
# too many tries: the server says wait
es.enrol_status = 429
check(command(port, "kmwfzrtqbn") == 204, "enrolment: the code can be given again")
check(next_data(r, "ENROLLING The server asks to wait") is not None, "enrolment: 429: the page says the server asks to wait")
c.close()
p.send_signal(signal.SIGTERM); p.wait(timeout=10)

# the server cannot be reached: the page says it is trying again
es.stop()
p, port = start(["-E", es.url, "-n", SERIAL, "-r", "1"], script=FAKE_CLIENT, env={"LOG": log}, peers_file=False)
c, r = events(port)
next_data(r, "NEED_CODE")
command(port, "kmwfzrtqbn")
got = next_data(r, "ENROLLING Trying again: cannot reach the server")
check(got is not None, "enrolment: no server: the page says it is trying again")
c.close()
p.send_signal(signal.SIGTERM)
check(p.wait(timeout=10) == 0, "enrolment: the bridge stops while a retry is waiting")

# settings that are refused
q = subprocess.run([BRIDGE, "-p", "0", "-E", "http://example.org", "-n", SERIAL, "--", "/bin/true"], capture_output=True, text=True, timeout=10)
check(q.returncode == 2, "enrolment: plain http to another machine is refused")
q = subprocess.run([BRIDGE, "-p", "0", "-E", "https://example.org", "-n", "zz", "--", "/bin/true"], capture_output=True, text=True, timeout=10)
check(q.returncode == 2, "enrolment: a serial that is not hex is refused")
p, port = start()
check(command(port, "kmwfzrtqbn") == 404, "no -E: /enrol is not there")
p.send_signal(signal.SIGTERM); p.wait(timeout=10)

# ---- the Wi-Fi screen: wifi-helper is a second program with pipes
FAKE_WIFI = """#!/bin/sh
while IFS= read -r line; do
  echo "$line" >> "$WLOG"
  case "$line" in
    SCAN) echo "NETWORK 486f6d65 -40 secured"; echo "NETWORK 43616665 -70 open"; echo SCAN_END ;;
    "CONNECT 486f6d65 secretwifipw") echo CONNECTED ;;
    "CONNECT 486f6d65 "*) echo "FAILED wrong password" ;;
    CONNECT*) echo CONNECTED ;;
    USE_SAVED) echo "${SAVED:-CONNECTED}" ;;
    QUIT) exit 0 ;;
  esac
done
"""


def helper(d, body=FAKE_WIFI):
    path = os.path.join(d, "wifi-helper.sh")
    with open(path, "w") as f:
        f.write(body)
    os.chmod(path, 0o755)
    return path


def wifi(port, text, headers=POST):
    return req(port, "POST", "/wifi", text, headers)[0]


def next_wifi(resp, kind=None, tries=30):
    for _ in range(tries):
        line = next_data(resp, tries=3)
        if line and line.startswith("WIFI "):
            v = json.loads(line[5:])
            if kind is None or v["kind"] == kind:
                return v
    return None


d = tempfile.mkdtemp()
wlog = os.path.join(d, "wifi.log")
p, port = start(["-w", helper(d), "-W", "1"], env={"WLOG": wlog}, peers_file=False)
c, r = events(port)
v = next_wifi(r, "list")
check(v is not None and [i["label"] for i in v["items"]] == ["Saved network", "Home", "Cafe (open)", "Scan again", "Skip Wi-Fi"],
      "wifi: the page gets the list the helper found")
check(wait_for(wlog, "SCAN"), "wifi: the helper was asked to scan at the start")
# nothing chosen: the saved network is used when the countdown ends
check(wait_for(wlog, "USE_SAVED", tries=40), "wifi: the saved network is used when the countdown runs out")
check(next_wifi(r, "done") is not None, "wifi: and the screen is done when it connects")
c.close()
c, r = events(port)
check(next_wifi(r, "done") is not None, "wifi: a late browser gets the view")
c.close()
p.send_signal(signal.SIGTERM)
check(p.wait(timeout=10) == 0, "wifi: SIGTERM ends the bridge and the helper")

# choose, password, connect; the password goes to the helper only
d = tempfile.mkdtemp()
wlog = os.path.join(d, "wifi.log")
p, port = start(["-w", helper(d), "-W", "600"], env={"WLOG": wlog}, peers_file=False)
c, r = events(port)
next_wifi(r, "list")
check(wifi(port, "choose 486f6d65") == 204, "wifi: a network is chosen")
v = next_wifi(r, "password")
check(v is not None and v["title"] == "Password for Home", "wifi: the page is asked for the password")
wifi(port, "password short")
v = next_wifi(r, "password")
check(v is not None and v["title"].startswith("8 to 63"), "wifi: a short password is refused by the screen")
wifi(port, "password wrongpassword")
v = next_wifi(r, "list")
check(v is not None and v["title"] == "Could not connect: wrong password", "wifi: a failed connection shows the reason")
wifi(port, "choose 486f6d65")
wifi(port, "password secretwifipw")
check(next_wifi(r, "done") is not None, "wifi: the right password connects")
log_text = open(wlog).read()
check("CONNECT 486f6d65 secretwifipw" in log_text, "wifi: the helper got the password")
seen = []
c.sock.settimeout(1.0)
try:
    for _ in range(20):
        t = next_data(r, tries=1)
        if t:
            seen.append(t)
except (TimeoutError, OSError):
    pass
check(all("secretwifipw" not in l and "wrongpassword" not in l for l in seen), "wifi: the browser never sees a password")
c.close()
p.send_signal(signal.SIGTERM)
check(p.wait(timeout=10) == 0, "wifi: the bridge ends")
errors = p.stderr.read()
check("secretwifipw" not in errors and "wrongpassword" not in errors, "wifi: no password in the log")

# what is refused
d = tempfile.mkdtemp()
p, port = start(["-w", helper(d)], env={"WLOG": os.path.join(d, "w.log")}, peers_file=False)
check(wifi(port, "nonsense") == 400, "wifi: a word that is not an answer is refused")
check(wifi(port, "choose 48\nQUIT") == 400, "wifi: a newline is refused")
check(wifi(port, "password " + "x" * 200) == 413, "wifi: a long body is refused")
check(wifi(port, "cancel", {}) == 403, "wifi: no X-Softphone header: refused")
p.send_signal(signal.SIGTERM); p.wait(timeout=10)
p, port = start()
check(wifi(port, "cancel") == 404, "no -w: /wifi is not there")
p.send_signal(signal.SIGTERM); p.wait(timeout=10)

# the helper is gone: the screen is done
d = tempfile.mkdtemp()
p, port = start(["-w", helper(d, "#!/bin/sh\nexit 0\n")], peers_file=False)
c, r = events(port)
check(next_wifi(r, "done") is not None, "wifi: the helper has gone: the page carries on")
c.close()
p.send_signal(signal.SIGTERM); p.wait(timeout=10)

# an enrolled device: the saved network unasked; enrolment waits for the network
es = EnrolServer()
d = tempfile.mkdtemp()
wlog = os.path.join(d, "wifi.log")
log = os.path.join(d, "client.log")
p, port = start(["-E", es.url, "-n", SERIAL, "-r", "1", "-w", helper(d), "-W", "600"], script=FAKE_CLIENT,
                env={"LOG": log, "WLOG": wlog, "SAVED": "FAILED no answer"}, peers_file=False)
c, r = events(port)
v = next_wifi(r, "list")
check(v is not None and v["title"] == "Could not connect: no answer", "wifi: the saved network fails: the list, with the reason")
check(open(wlog).read().startswith("USE_SAVED\nSCAN"), "wifi: an enrolled device tried the saved network first")
check(command(port, "kmwfzrtqbn") == 204, "wifi: a code can be given meanwhile")
time.sleep(3.5)
check(not es.posts, "wifi: the server is not asked while there is no network")
wifi(port, "choose 43616665")
check(next_wifi(r, "done") is not None, "wifi: the open network connects")
for _ in range(100):
    if es.posts:
        break
    time.sleep(0.1)
check(es.posts and es.posts[0][0] == "/enrol", "wifi: with the network, enrolment goes on")
c.close()
p.send_signal(signal.SIGTERM); p.wait(timeout=10)
es.stop()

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
