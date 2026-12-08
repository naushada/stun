#!/usr/bin/env python3
"""End to end test of oled-ui with a fake web-bridge and fake buttons: no screen, no GPIO.

  oled_ui_test.py <path to oled-ui>

The fake bridge serves /events (an event stream), /peers and /command like web-bridge does
(HTTP/1.1, the stream chunked), and checks the Host and X-Softphone headers as the real one
does. The buttons are letters written to a FIFO; the screen is a file that holds the last frame.
"""
import http.server
import os
import queue
import signal
import subprocess
import sys
import tempfile
import threading
import time

UI = sys.argv[1]
failures = 0


def check(ok, what):
    global failures
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        failures += 1


class Bridge:
    def __init__(self, port=0):
        self.commands = []
        self.events = queue.Queue()
        self.bad_requests = []
        self.stream_open = threading.Event()
        self.streams = 0
        self.peers = "sip:alice@example.org Alice\nsip:bob@example.org Bob\n"
        self.reply = {"CALL": ["RINGING", "CONNECTED"], "ANSWER": ["CONNECTED"], "DECLINE": ["ENDED declined"],
                      "HANGUP": ["ENDED hung up"]}
        outer = self

        class H(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def host_ok(self):
                if not (self.headers.get("Host") or "").startswith("localhost:"):
                    outer.bad_requests.append(("host", self.path))
                    return False
                return True

            def do_GET(self):
                if not self.host_ok():
                    self.send_error(403)
                    return
                if self.path == "/peers":
                    data = outer.peers.encode()
                    self.send_response(200)
                    self.send_header("Content-Length", str(len(data)))
                    self.end_headers()
                    self.wfile.write(data)
                elif self.path == "/events":
                    outer.streams += 1
                    self.send_response(200)
                    self.send_header("Content-Type", "text/event-stream")
                    self.send_header("Transfer-Encoding", "chunked")
                    self.end_headers()
                    outer.stream_open.set()
                    self.chunk(": connected\n\n")
                    # the state a late browser gets
                    for line in outer.initial:
                        self.chunk("data: " + line + "\n\n")
                    while True:
                        try:
                            line = outer.events.get(timeout=0.2)
                        except queue.Empty:
                            if outer.closing:
                                break
                            continue
                        if line is None:
                            break
                        self.chunk("data: " + line + "\n\n")
                    self.wfile.write(b"0\r\n\r\n")
                    self.close_connection = True
                else:
                    self.send_error(404)

            def chunk(self, text):
                data = text.encode()
                self.wfile.write(b"%x\r\n%s\r\n" % (len(data), data))
                self.wfile.flush()

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
                if not self.host_ok() or self.headers.get("X-Softphone") != "1" or self.path != "/command":
                    outer.bad_requests.append(("post", self.path))
                    self.send_response(403)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                outer.commands.append(body)
                self.send_response(204)
                self.send_header("Content-Length", "0")
                self.end_headers()
                for line in outer.reply.get(body.split(" ")[0], []):
                    outer.events.put(line)

            def log_message(self, *a):
                pass

        self.initial = ["REGISTERED"]
        self.closing = False
        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", port), H)
        self.httpd.daemon_threads = True
        self.port = self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def stop(self):
        self.closing = True
        self.httpd.shutdown()
        self.httpd.server_close()


def wait_for(cond, limit=6.0):
    end = time.time() + limit
    while time.time() < end:
        if cond():
            return True
        time.sleep(0.05)
    return False


class Ui:
    def __init__(self, bridge, d):
        self.frame = os.path.join(d, "frame.txt")
        self.keys = os.path.join(d, "keys")
        self.p = subprocess.Popen([UI, "-p", str(bridge.port), "-f", self.frame, "-k", self.keys],
                                  stderr=subprocess.PIPE, text=True)

    def key(self, letters):
        with open(self.keys, "w") as f:
            f.write(letters)

    def art(self):
        try:
            with open(self.frame) as f:
                return f.read()
        except FileNotFoundError:
            return ""

    def changed_from(self, before):
        return wait_for(lambda: self.art() not in ("", before))

    def stop(self):
        self.p.send_signal(signal.SIGTERM)
        try:
            code = self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.kill()
            code = None
        return code


with tempfile.TemporaryDirectory() as d:
    b = Bridge()
    ui = Ui(b, d)
    check(wait_for(lambda: ui.art() != "" and b.streams == 1), "the first frame is drawn and the stream is open")
    lines = ui.art().split("\n")
    check(len(lines) == 65 and all(len(l) == 128 for l in lines[:64]) and lines[64] == "", "a frame is 64 lines of 128 columns")
    time.sleep(0.5)
    ready = ui.art()
    check("#" in ready, "the Ready screen is not blank")

    # choose the second phone and call it
    ui.key("d")
    check(ui.changed_from(ready), "Down moves the choice (the frame changes)")
    time.sleep(1.2)  # past the guard
    ui.key("s")
    check(wait_for(lambda: b.commands == ["CALL sip:bob@example.org"]), "Select calls the chosen phone: " + str(b.commands))
    check(wait_for(lambda: ui.art() != ready) , "the screen follows the call")
    time.sleep(1.2)
    ui.key("b")
    check(wait_for(lambda: b.commands[-1:] == ["HANGUP"]), "B hangs up")
    time.sleep(0.5)

    # an incoming call: the screen changes at once, the guard holds back an early press
    before = ui.art()
    b.events.put("INCOMING sip:carol@example.org Carol Smith")
    check(ui.changed_from(before), "an incoming call changes the screen")
    incoming = ui.art()
    ui.key("a")  # at once: ignored
    time.sleep(0.4)
    check("ANSWER" not in b.commands, "an early A is ignored")
    time.sleep(1.0)
    ui.key("b")
    check(wait_for(lambda: b.commands[-1:] == ["DECLINE"]), "B declines")
    check(ui.changed_from(incoming), "the screen leaves the call after ENDED")
    time.sleep(1.2)
    b.events.put("INCOMING sip:carol@example.org Carol Smith")
    time.sleep(1.3)
    ui.key("a")
    check(wait_for(lambda: b.commands[-1:] == ["ANSWER"]), "A answers")
    time.sleep(1.3)
    ui.key("s")
    check(wait_for(lambda: b.commands[-1:] == ["HANGUP"]), "Select hangs up a call that is up")
    check(b.bad_requests == [], "every request had the right Host and X-Softphone header: " + str(b.bad_requests))

    # letters that are not buttons do nothing
    n = len(b.commands)
    ui.key("xyz\n")
    time.sleep(0.4)
    check(len(b.commands) == n, "other letters do nothing")

    # the bridge goes away: the screen says so, and it comes back by itself
    before = ui.art()
    b.events.put(None)
    check(ui.changed_from(before), "a lost stream shows on the screen")
    offline = ui.art()
    check(wait_for(lambda: b.streams == 2, 8), "the UI opens the stream again by itself")
    check(wait_for(lambda: ui.art() != offline), "and the Ready screen is back")
    check(ui.p.poll() is None, "the UI keeps running")
    code = ui.stop()
    check(code == 0, "SIGTERM ends it cleanly (code %s)" % code)
    check("#" not in ui.art(), "the screen is dark after it stops")
    b.stop()

# the bridge is not there at the start: the UI waits for it
with tempfile.TemporaryDirectory() as d:
    import socket
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    ui = Ui(type("B", (), {"port": port})(), d)
    check(wait_for(lambda: ui.art() != ""), "without a bridge a frame is still drawn")
    first = ui.art()
    b = Bridge(port)
    check(wait_for(lambda: b.streams == 1, 8), "the UI connects when the bridge appears")
    check(wait_for(lambda: ui.art() != first), "and the screen changes")
    ui.stop()
    b.stop()

# a bad option
r = subprocess.run([UI, "-g", "1,2,3"], capture_output=True, text=True)
check(r.returncode == 2 and "-g wants five numbers" in r.stderr, "a bad -g is refused")
r = subprocess.run([UI, "-f", "/nonexistent-dir/frame.txt", "-k", "/nonexistent-dir/keys"], capture_output=True, text=True)
check(r.returncode == 1, "an input that cannot be made stops the UI")

print("failures: %d" % failures)
sys.exit(1 if failures else 0)
