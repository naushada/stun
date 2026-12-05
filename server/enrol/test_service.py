import base64
import contextlib
import http.client
import io
import json
import os
import socket
import stat
import threading
import unittest

import enrol
import service
from test_devices import SERIAL
from test_enrol import Base, DOMAIN


class Connection(http.client.HTTPConnection):
    def __init__(self, path):
        super().__init__("localhost", timeout=10)
        self.path = path

    def connect(self):
        self.sock = socket.socket(socket.AF_UNIX)
        self.sock.settimeout(10)
        self.sock.connect(self.path)


class Served(Base):
    def setUp(self):
        super().setUp()
        self.seconds = 1000.0
        self.socket = os.path.join(self.dir.name, "enrol.sock")
        self.log = io.StringIO()
        self.redirect = contextlib.redirect_stderr(self.log)
        self.redirect.__enter__()
        self.server = service.Server(self.socket, self.service,
                                     service.Limits(clock=lambda: self.seconds))
        self.thread = threading.Thread(target=self.server.serve_forever, args=(0.05,))
        self.thread.start()

    def tearDown(self):
        self.server.shutdown()
        self.thread.join()
        self.server.server_close()
        self.redirect.__exit__(None, None, None)
        super().tearDown()

    def post(self, path, body, address="198.51.100.1", method="POST", headers=None):
        connection = Connection(self.socket)
        data = body if isinstance(body, (bytes, str)) else json.dumps(body)
        sent = {"X-Client-Address": address} if address else {}
        sent.update(headers or {})
        connection.request(method, path, data, sent)
        response = connection.getresponse()
        text = response.read()
        connection.close()
        return response.status, json.loads(text), response

    def enrol(self, code=None, serial=SERIAL, **kw):
        return self.post("/enrol", {"serial": serial, "code": code or self.code}, **kw)


class Requests(Served):
    def test_enrol_and_confirm(self):
        status, reply, response = self.enrol()
        self.assertEqual(status, 200)
        self.assertEqual(sorted(reply), ["list_password", "list_user", "name", "sip_password",
                                         "sip_username"])
        self.assertEqual(response.getheader("Cache-Control"), "no-store")
        status, _, _ = self.post("/confirm", {"serial": SERIAL,
                                              "sip_password": reply["sip_password"]})
        self.assertEqual(status, 200)
        self.assertEqual(self.record()["state"], "active")
        self.assertEqual(self.enrol()[0], 403)

    def test_secrets_are_not_logged(self):
        reply = self.enrol()[1]
        self.post("/confirm", {"serial": SERIAL, "sip_password": reply["sip_password"]})
        self.enrol("zzzzzzzzzz")
        self.post("/enrol", '{"serial": "x\\nfake line", "code": "qqqqqqqqqq"}')
        log = self.log.getvalue()
        self.assertIn(SERIAL, log)
        self.assertIn("198.51.100.1", log)
        for secret in (self.code, reply["sip_password"], "zzzzzzzzzz", "qqqqqqqqqq", "fake line"):
            self.assertNotIn(secret, log)

    def test_bad_requests(self):
        for body in ["", "not json", "[]", '"x"', b"\xff\xfe", "x" * 5000, "[" * 900]:
            self.assertEqual(self.post("/enrol", body)[0], 400, body[:20])
        self.assertEqual(self.post("/enrol", {})[0], 403)
        self.assertEqual(self.post("/other", {})[0], 404)
        for headers in [{"Content-Length": "-1"}, {"Content-Length": "abc"}]:
            self.assertEqual(self.post("/enrol", "{}", headers=headers)[0], 400)
        self.assertEqual(self.post("/enrol", {}, method="GET")[0], 404)
        self.assertEqual(self.post("/enrol", {}, method="PUT")[0], 501)
        self.assertEqual(self.calls, [])

    def test_address_must_be_given(self):
        for address in [None, "nonsense"]:
            self.assertEqual(self.enrol(address=address)[0], 400, address)
        self.assertEqual(self.calls, [])

    def test_unavailable(self):
        self.fail = {"add", "passwd"}
        self.assertEqual(self.enrol()[0], 503)

    def test_damaged_records(self):
        with open(self.file, "w") as f:
            f.write("junk")
        self.assertEqual(self.enrol()[0], 503)

    def test_socket_is_not_open_to_everyone(self):
        self.assertEqual(stat.S_IMODE(os.stat(self.socket).st_mode), 0o660)

    def test_restart_over_an_old_socket(self):
        again = os.path.join(self.dir.name, "old.sock")
        for _ in range(2):
            service.Server(again, self.service, service.Limits()).server_close()


class ListAuth(Served):
    def auth(self, user, password, address="198.51.100.1", header=None):
        connection = Connection(self.socket)
        value = header if header is not None else "Basic " + base64.b64encode(
            ("%s:%s" % (user, password)).encode()).decode()
        headers = {"X-Client-Address": address}
        if value:
            headers["Authorization"] = value
        connection.request("GET", "/auth/list", headers=headers)
        response = connection.getresponse()
        response.read()
        connection.close()
        return response

    def test_device_login(self):
        password = self.enrol()[1]["list_password"]
        for _ in range(100):  # fetching is not limited
            self.assertEqual(self.auth(SERIAL, password).status, 200)
        self.assertNotIn(password, self.log.getvalue())

    def test_refused(self):
        response = self.auth(SERIAL, "wrong")
        self.assertEqual(response.status, 401)
        self.assertTrue(response.getheader("WWW-Authenticate").startswith("Basic"))
        headers = ["", "Basic", "Basic !!!", "Bearer x", "Basic " + "A" * 5000,
                   "Basic " + base64.b64encode(b"\xff\xfe").decode()]
        for i, header in enumerate(headers):  # each from its own address: no waiting
            self.assertEqual(self.auth("", "", header=header, address="203.0.113.%d" % i).status,
                             401, header[:20])

    def test_guessing_is_slowed(self):
        password = self.enrol()[1]["list_password"]
        for _ in range(5):
            self.assertEqual(self.auth(SERIAL, "wrong", "203.0.113.2").status, 401)
        self.assertEqual(self.auth(SERIAL, password, "203.0.113.2").status, 429)
        self.assertEqual(self.auth(SERIAL, password).status, 200)  # the owner
        for i in range(40):
            status = self.auth("%08x" % i, "x", "203.0.113.3").status
        self.assertEqual(status, 429)


class Limited(Served):
    def test_wrong_codes_make_that_address_wait(self):
        for _ in range(5):
            self.assertEqual(self.enrol("zzzzzzzzzz")[0], 403)
        status, _, response = self.enrol()  # even the right one, for now
        self.assertEqual(status, 429)
        self.assertEqual(response.getheader("Retry-After"), "900")
        # nobody else is affected: the owner still gets in
        self.assertEqual(self.enrol(address="203.0.113.99")[0], 200)
        self.seconds += 901
        self.assertEqual(self.enrol()[0], 200)

    def test_requests_per_minute(self):
        for i in range(30):
            self.assertEqual(self.enrol("zzzzzzzzzz", serial="%08x" % i)[0], 403)
        self.assertEqual(self.enrol()[0], 429)
        self.assertEqual(self.enrol(address="203.0.113.99")[0], 200)
        self.seconds += 61
        self.assertEqual(self.enrol()[0], 200)

    def test_one_ipv6_network_counts_as_one(self):
        for i in range(5):
            self.assertEqual(self.enrol("zzzzzzzzzz", address="2001:db8:1:2::%d" % i)[0], 403)
        self.assertEqual(self.enrol(address="2001:db8:1:2:ffff::1")[0], 429)
        self.assertEqual(self.enrol(address="2001:db8:1:3::1")[0], 200)


class Memory(unittest.TestCase):
    def test_old_entries_are_dropped(self):
        now = [0.0]
        limits = service.Limits(clock=lambda: now[0])
        for i in range(1000):
            limits.allow("a%d" % i, "s")
            limits.failed("a%d" % i, "s")
        now[0] = 10000
        limits.allow("b", "s")
        self.assertEqual((len(limits.requests), len(limits.failures)), (1, 0))


if __name__ == "__main__":
    unittest.main()
