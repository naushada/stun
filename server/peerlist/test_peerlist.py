import json
import os
import stat
import tempfile
import unittest

import peerlist


def dump(*records):
    """`kamctl ul show` output; each record is (aor, [seconds left, ...])."""
    aors = [{"Info": {"AoR": aor, "HashID": 1, "Contacts": [
                {"Contact": {"Address": "sip:192.0.2.1:5092", "Expires": e,
                             "Received": "sip:198.51.100.7:32203"}} for e in expires]}}
            for aor, expires in records]
    return json.dumps({"jsonrpc": "2.0", "id": 1, "result": {"Domains": [
        {"Domain": {"Domain": "location", "Size": 1024, "AoRs": aors,
                    "Stats": {"Records": len(aors)}}}]}})


SERVER = "203.0.113.5:5080"


class Lines(unittest.TestCase):
    def test_registered_users_sorted(self):
        self.assertEqual(peerlist.peer_list(dump(("bob", [3565]), ("alice", [10])), SERVER),
                         "sip:alice@203.0.113.5:5080 alice\n"
                         "sip:bob@203.0.113.5:5080 bob\n")

    def test_no_addresses_are_published(self):
        text = peerlist.peer_list(dump(("bob", [60])), SERVER)
        self.assertNotIn("192.0.2.1", text)
        self.assertNotIn("198.51.100.7", text)

    def test_device_names(self):
        names = {"aaaaaaaa": "Reception", "bbbbbbbb": "kitchen"}
        self.assertEqual(
            peerlist.peer_list(dump(("aaaaaaaa", [9]), ("bbbbbbbb", [9]), ("bob", [9])),
                               SERVER, names),
            "sip:bob@203.0.113.5:5080 bob\n"
            "sip:bbbbbbbb@203.0.113.5:5080 kitchen\n"
            "sip:aaaaaaaa@203.0.113.5:5080 Reception\n")

    def test_names_are_read_from_the_device_records(self):
        record = ('    ["%s"] = { name = "%s", state = "%s", code = "", first_used = "", '
                  'secret = "", list = "", account = true, updated = "2026-01-01T00:00:00Z" },\n')
        with tempfile.NamedTemporaryFile("w", suffix=".lua") as f:
            f.write("return {\n  devices = {\n" + record % ("aaaaaaaa", "Front desk", "active")
                    + record % ("bbbbbbbb", "Old", "revoked") + "  },\n}\n")
            f.flush()
            self.assertEqual(peerlist.device_names(f.name), {"aaaaaaaa": "Front desk"})
        self.assertEqual(peerlist.device_names("/no/such/file"), {})

    def test_nobody(self):
        self.assertEqual(peerlist.peer_list(dump(), SERVER), "")

    def test_domain_in_aor_and_duplicates(self):
        self.assertEqual(
            peerlist.peer_list(dump(("bob@example.com", [60]), ("bob", [60, 90])), SERVER),
            "sip:bob@203.0.113.5:5080 bob\n")

    def test_expired_and_empty_records_are_left_out(self):
        self.assertEqual(peerlist.peer_list(dump(("a", []), ("b", [0]), ("c", ["expired"]),
                                                 ("d", ["deleted"])), SERVER), "")
        self.assertIn("e", peerlist.peer_list(dump(("e", ["permanent"])), SERVER))

    def test_names_that_would_break_the_list(self):
        bad = ["a b", "a\nsip:evil@x y", "a@b@c d", "<x>", "", "u" * 65, "a;p=1", "a:b"]
        self.assertEqual(peerlist.peer_list(dump(*[(n, [60]) for n in bad if "@" not in n]),
                                            SERVER), "")

    def test_at_most_500(self):
        text = peerlist.peer_list(dump(*[("u%04d" % i, [60]) for i in range(600)]), SERVER)
        self.assertEqual(len(text.splitlines()), 500)

    def test_not_the_expected_output(self):
        for text in ["", "ERROR: no fifo", "{}", '{"error": {"code": 500}}', "[]"]:
            with self.assertRaises(ValueError, msg=text):
                peerlist.peer_list(text, SERVER)


class Update(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.out = os.path.join(self.dir.name, "peers.txt")

    def tearDown(self):
        self.dir.cleanup()

    def read(self):
        with open(self.out) as f:
            return f.read()

    def test_writes_readable_file(self):
        os.umask(0o077)
        self.assertTrue(peerlist.update(["echo", dump(("bob", [60]))], SERVER, self.out))
        self.assertEqual(self.read(), "sip:bob@203.0.113.5:5080 bob\n")
        self.assertEqual(stat.S_IMODE(os.stat(self.out).st_mode), 0o644)
        self.assertEqual(os.listdir(self.dir.name), ["peers.txt"])

    def test_failure_empties_the_list(self):
        for command in [["false"], ["/no/such/program"], ["echo", "oops"], ["sleep", "5"]]:
            peerlist.update(["echo", dump(("bob", [60]))], SERVER, self.out)
            self.assertFalse(peerlist.update(command, SERVER, self.out, timeout=0.5), command)
            self.assertEqual(self.read(), "", command)


if __name__ == "__main__":
    unittest.main()
