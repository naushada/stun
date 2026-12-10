#!/usr/bin/env python3
"""The enrolment service: POST /enrol and /confirm on a local socket, and
GET /auth/list, by which the web server checks a peer list login: a device's own, or any
SIP account's user name and password.

Only the web server may reach the socket. It must pass the device's address in
X-Client-Address, which the limits are counted by.
"""
import argparse
import base64
import collections
import http.server
import ipaddress
import json
import os
import socketserver
import sys
import threading
import time

import devices
import enrol
import sip_logins

BODY_LIMIT = 1024
PER_MINUTE = 30      # requests from one address
WRONG_LIMIT = 5      # wrong attempts from one address at one serial,
WAIT_SECONDS = 900   # then it waits this long


class Limits:
    """Counted in memory, per source address. A serial itself is never locked."""

    def __init__(self, clock=time.monotonic):
        self.clock = clock
        self.lock = threading.Lock()
        self.requests = collections.defaultdict(collections.deque)  # address: times
        self.failures = {}  # (address, serial): [count, time of the last]
        self.swept = clock()

    def allow(self, address, serial, count_it=True):
        """Seconds to wait; 0 to go ahead. Without count_it the request does not
        use up the address's allowance: only its failure will."""
        with self.lock:
            now = self.clock()
            self._sweep(now)
            count, last = self.failures.get((address, serial), (0, 0))
            if count >= WRONG_LIMIT and now - last < WAIT_SECONDS:
                return int(WAIT_SECONDS - (now - last))
            times = self.requests[address]
            while times and now - times[0] >= 60:
                times.popleft()
            if len(times) >= PER_MINUTE:
                return int(60 - (now - times[0])) + 1
            if count_it:
                times.append(now)
            return 0

    def failed(self, address, serial, count_request=False):
        with self.lock:
            count, last = self.failures.get((address, serial), (0, 0))
            now = self.clock()
            if count_request:
                self.requests[address].append(now)
            if now - last >= WAIT_SECONDS:
                count = 0
            self.failures[(address, serial)] = (count + 1, now)

    def _sweep(self, now):
        if now - self.swept < 60:
            return
        self.swept = now
        for address in [a for a, t in self.requests.items() if not t or now - t[-1] >= 60]:
            del self.requests[address]
        for key in [k for k, (_, last) in self.failures.items() if now - last >= WAIT_SECONDS]:
            del self.failures[key]


def source(text):
    """What limits are counted by: an IPv4 address, or an IPv6 /64."""
    address = ipaddress.ip_address(text or "")
    if address.version == 6:
        if address.ipv4_mapped:
            return str(address.ipv4_mapped)
        return str(ipaddress.ip_network((address, 64), strict=False))
    return str(address)


def basic(header):
    """(user, password) of a Basic Authorization header, or (None, None)."""
    try:
        kind, value = (header or "").split(" ", 1)
        if kind.lower() != "basic" or len(value) > BODY_LIMIT:
            return None, None
        user, password = base64.b64decode(value, validate=True).decode("utf-8").split(":", 1)
        return user, password
    except ValueError:
        return None, None


class Handler(http.server.BaseHTTPRequestHandler):
    timeout = 10  # a request that stalls is dropped
    FIELDS = {"/enrol": "code", "/confirm": "sip_password"}

    def do_GET(self):
        if self.path != "/auth/list":
            return self.answer(404, {"error": "not found"})
        try:
            address = source(self.headers.get("X-Client-Address"))
        except ValueError:
            return self.answer(400, {"error": "bad request"})
        user, password = basic(self.headers.get("Authorization"))
        known = user is not None and sip_logins.USER.fullmatch(user.lower())
        label = user.lower() if known else "?"
        wait = self.server.limits.allow(address, label, count_it=False)
        if wait:
            return self.answer(429, {"error": "wait"}, {"Retry-After": str(wait)})
        try:
            if not self.good_login(user, password):
                raise enrol.Refused()
        except enrol.Refused:
            self.server.limits.failed(address, label, count_request=True)
            self.note(label, address, "refused")
            return self.answer(401, {"error": "refused"},
                               {"WWW-Authenticate": 'Basic realm="softphone"'})
        except (devices.Problem, sip_logins.Unavailable, OSError) as e:
            self.note(label, address, "unavailable %s" % type(e).__name__)
            return self.answer(503, {"error": "unavailable"})
        self.answer(200, {})  # not logged: every device asks all the time

    def good_login(self, user, password):
        """A device's own list login, or a SIP login of the domain."""
        if user is None:
            return False
        if devices.SERIAL.fullmatch(user.lower()):
            try:
                self.server.service.list_login(user, password)
                return True
            except enrol.Refused:
                pass  # a device may also use its SIP login
        sip = self.server.sip
        return sip is not None and sip.check(user, password)

    def do_POST(self):
        if self.path not in self.FIELDS:
            return self.answer(404, {"error": "not found"})
        try:
            address = source(self.headers.get("X-Client-Address"))
            length = int(self.headers.get("Content-Length", ""))
            if not 0 <= length <= BODY_LIMIT:
                raise ValueError("length")
            request = json.loads(self.rfile.read(length).decode("utf-8"))
            if not isinstance(request, dict):
                raise ValueError("not an object")
        except (ValueError, RecursionError):
            return self.answer(400, {"error": "bad request"})

        serial = request.get("serial")
        # only a well-formed serial is ever logged or counted by name
        known = isinstance(serial, str) and devices.SERIAL.fullmatch(serial.lower())
        label = serial.lower() if known else "?"
        wait = self.server.limits.allow(address, label)
        if wait:
            self.note(label, address, "limited")
            return self.answer(429, {"error": "wait"}, {"Retry-After": str(wait)})
        try:
            secret = request.get(self.FIELDS[self.path])
            if self.path == "/enrol":
                reply = self.server.service.enrol(serial, secret)
            else:
                self.server.service.confirm(serial, secret)
                reply = {}
        except enrol.Refused:
            self.server.limits.failed(address, label)
            self.note(label, address, "refused")
            return self.answer(403, {"error": "refused"})
        except (enrol.Unavailable, devices.Problem, OSError) as e:
            self.note(label, address, "unavailable %s %s" % (type(e).__name__, e))
            return self.answer(503, {"error": "unavailable"})
        self.note(label, address, "ok")
        self.answer(200, reply)

    def answer(self, status, body, headers=None):
        data = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        for name, value in (headers or {}).items():
            self.send_header(name, value)
        self.end_headers()
        self.wfile.write(data)

    def send_error(self, code, message=None, explain=None):
        self.answer(code, {"error": "bad request"})  # JSON, nothing echoed

    def note(self, serial, address, outcome):
        print("%s %s from %s: %s" % (self.path, serial, address, outcome),
              file=sys.stderr, flush=True)

    def log_message(self, *args):
        pass  # the default line would repeat whatever the caller sent


class Server(socketserver.ThreadingMixIn, socketserver.UnixStreamServer):
    daemon_threads = True

    def __init__(self, path, service, limits, sip=None):
        self.service = service
        self.limits = limits
        self.sip = sip  # sip_logins.SipLogins: lets any SIP account fetch the peer list
        if os.path.exists(path):
            os.unlink(path)  # left by an earlier run
        old = os.umask(0o117)  # owner and group only, from the start
        try:
            super().__init__(path, Handler)
        finally:
            os.umask(old)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--socket", default="/run/softphone-enrol/enrol.sock")
    parser.add_argument("--file", default="/var/lib/softphone-enrol/devices.lua")
    parser.add_argument("--domain", default=os.environ.get("ENROL_SIP_DOMAIN"))
    args = parser.parse_args()
    if not args.domain:
        parser.error("give the SIP domain: --domain or ENROL_SIP_DOMAIN")
    sip = sip_logins.SipLogins(args.domain)
    with Server(args.socket, enrol.Service(args.file, args.domain), Limits(), sip) as server:
        server.serve_forever()


if __name__ == "__main__":
    sys.exit(main())
