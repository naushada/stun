import datetime
import re
import unittest

import devices
import enrol
from test_devices import SERIAL, Case

DOMAIN = "203.0.113.5"
START = datetime.datetime(2026, 1, 1, tzinfo=datetime.timezone.utc)


class Base(Case):
    def setUp(self):
        super().setUp()
        self.time = START
        self.accounts = {}  # what Kamailio would hold
        self.code = self.add()
        self.service = enrol.Service(self.file, DOMAIN, kamctl=self.fake_kamctl,
                                     clock=lambda: self.time)

    def fake_kamctl(self, args):
        self.calls.append(args)
        if args[0] in self.fail:
            return False
        if args[0] == "add":
            if args[1] in self.accounts:
                return False
            self.accounts[args[1]] = args[2]
        elif args[0] == "passwd":
            if args[1] not in self.accounts:
                return False
            self.accounts[args[1]] = args[2]
        return True

    def refused(self, serial, code):
        with self.assertRaises(enrol.Refused):
            self.service.enrol(serial, code)


class Enrol(Base):
    def test_creates_the_account(self):
        reply = self.service.enrol(SERIAL, self.code)
        self.assertEqual((reply["name"], reply["sip_username"], reply["list_user"]),
                         ("Kitchen", SERIAL, SERIAL))
        self.assertRegex(reply["list_password"], r"^[a-z0-9]{24}$")
        self.assertNotEqual(reply["list_password"], reply["sip_password"])
        with open(self.file) as f:
            self.assertNotIn(reply["list_password"], f.read())
        self.assertRegex(reply["sip_password"], r"^[a-z0-9]{24}$")
        self.assertEqual(self.accounts, {SERIAL + "@" + DOMAIN: reply["sip_password"]})
        r = self.record()
        self.assertEqual((r["state"], r["account"], r["first_used"]),
                         ("waiting", True, "2026-01-01T00:00:00Z"))
        with open(self.file) as f:
            self.assertNotIn(reply["sip_password"], f.read())

    def test_serial_in_capitals(self):
        self.assertEqual(self.service.enrol(SERIAL.upper(), self.code)["sip_username"], SERIAL)

    def test_refusals_change_nothing(self):
        before = self.record()
        self.refused(SERIAL, "aaaaaaaaaa")
        self.refused("bbbbbbbb", self.code)
        for serial, code in [("", self.code), ("../x", self.code), (SERIAL, ""),
                             (SERIAL, "short"), (SERIAL, self.code.upper()),
                             (SERIAL, self.code + "a"), (None, None), (SERIAL, 5)]:
            self.refused(serial, code)
        self.assertEqual(self.record(), before)
        self.assertEqual(self.calls, [])

    def test_reply_lost_then_asked_again(self):
        first = self.service.enrol(SERIAL, self.code)["sip_password"]
        self.time += datetime.timedelta(hours=23)
        second = self.service.enrol(SERIAL, self.code)["sip_password"]
        self.assertNotEqual(first, second)
        self.assertEqual(list(self.accounts.values()), [second])
        self.assertEqual(self.record()["first_used"], "2026-01-01T00:00:00Z")

    def test_24_hours_from_first_use(self):
        self.service.enrol(SERIAL, self.code)
        self.time += datetime.timedelta(hours=24, seconds=1)
        self.refused(SERIAL, self.code)

    def test_unused_code_does_not_expire(self):
        self.time += datetime.timedelta(days=400)
        self.service.enrol(SERIAL, self.code)

    def test_revoked_is_refused(self):
        self.assertEqual(self.run_tool("revoke", SERIAL)[0], 0)
        self.refused(SERIAL, self.code)

    def test_kamailio_unavailable_keeps_the_code(self):
        self.fail = {"add", "passwd"}
        with self.assertRaises(enrol.Unavailable):
            self.service.enrol(SERIAL, self.code)
        self.assertTrue(self.record()["account"])  # revoke will make sure
        self.fail = set()
        self.service.enrol(SERIAL, self.code)


class Confirm(Base):
    def test_kills_the_code(self):
        password = self.service.enrol(SERIAL, self.code)["sip_password"]
        self.service.confirm(SERIAL, password)
        r = self.record()
        self.assertEqual((r["state"], r["code"], r["account"]), ("active", "", True))
        self.refused(SERIAL, self.code)
        self.service.confirm(SERIAL, password)  # the answer was lost: again

    def test_needs_the_password_just_issued(self):
        first = self.service.enrol(SERIAL, self.code)["sip_password"]
        second = self.service.enrol(SERIAL, self.code)["sip_password"]
        for serial, password in [(SERIAL, first), (SERIAL, "x"), (SERIAL, ""),
                                 ("bbbbbbbb", second), (SERIAL, None)]:
            with self.assertRaises(enrol.Refused):
                self.service.confirm(serial, password)
        self.assertEqual(self.record()["state"], "waiting")

    def test_late_confirmation_still_counts(self):
        password = self.service.enrol(SERIAL, self.code)["sip_password"]
        self.time += datetime.timedelta(days=3)
        self.service.confirm(SERIAL, password)

    def test_not_after_revoke_or_reopen(self):
        password = self.service.enrol(SERIAL, self.code)["sip_password"]
        for command in ("revoke", "reopen"):
            self.assertEqual(self.run_tool(command, SERIAL)[0], 0)
            with self.assertRaises(enrol.Refused):
                self.service.confirm(SERIAL, password)


class ListLogin(Base):
    def test_the_issued_password_only(self):
        old = self.service.enrol(SERIAL, self.code)["list_password"]
        reply = self.service.enrol(SERIAL, self.code)
        new = reply["list_password"]
        self.service.list_login(SERIAL, new)  # before confirming, too
        self.service.confirm(SERIAL, reply["sip_password"])
        self.service.list_login(SERIAL.upper(), new)
        for serial, password in [(SERIAL, old), (SERIAL, reply["sip_password"]), (SERIAL, ""),
                                 (SERIAL, None), ("bbbbbbbb", new), (None, new),
                                 (SERIAL, "\u00e9" * 24)]:
            with self.assertRaises(enrol.Refused, msg=repr(password)):
                self.service.list_login(serial, password)

    def test_gone_after_revoke_or_reopen(self):
        for command in ("revoke", "reopen"):
            password = self.service.enrol(SERIAL, self.code)["list_password"]
            self.assertEqual(self.run_tool(command, SERIAL)[0], 0)
            with self.assertRaises(enrol.Refused):
                self.service.list_login(SERIAL, password)
            out = self.run_tool("reopen", SERIAL)[1]
            self.code = re.search(r"code: (\S+)", out).group(1)


class Kamctl(unittest.TestCase):
    def test_removing_a_missing_account_is_success(self):
        missing = "ERROR: non-existent user 'x@y'\n"
        self.assertTrue(devices.succeeded(["rm", "x@y"], 1, missing))
        self.assertTrue(devices.succeeded(["rm", "x@y"], 0, ""))
        self.assertFalse(devices.succeeded(["rm", "x@y"], 1, "ERROR 2002: cannot connect"))
        self.assertFalse(devices.succeeded(["passwd", "x@y", "p"], 1, missing))




class InviteFlow(Base):
    def test_invite_code_enrols_once(self):
        status, out, _ = self.run_tool("invite", "Alice")
        self.assertEqual(status, 0)
        serial, code = re.search(r"invite code: (\w+)-(\w+)", out).groups()
        reply = self.service.enrol(serial, code)
        self.assertEqual((reply["name"], reply["sip_username"], reply["list_user"]),
                         ("Alice", serial, serial))
        self.assertIn("%s@%s" % (serial, DOMAIN), self.accounts)
        self.service.confirm(serial, reply["sip_password"])
        self.refused(serial, code)                     # spent
        self.refused(serial, self.code)                # another invite's code
        self.service.list_login(serial, reply["list_password"])
        self.assertEqual(self.run_tool("revoke", serial)[0], 0)
        with self.assertRaises(enrol.Refused):
            self.service.list_login(serial, reply["list_password"])


if __name__ == "__main__":
    unittest.main()
