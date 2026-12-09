import contextlib
import io
import os
import re
import shutil
import stat
import subprocess
import tempfile
import unittest

import devices

SERIAL = "00000000a1b2c3d4"


class Case(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.file = os.path.join(self.dir.name, "devices.lua")
        self.calls = []
        self.fail = set()

    def tearDown(self):
        self.dir.cleanup()

    def kamctl(self, args):
        self.calls.append(" ".join(args))
        return args[0] not in self.fail

    def run_tool(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            try:
                status = devices.main(["--file", self.file, "--domain", "203.0.113.5", *args],
                                      kamctl=self.kamctl)
            except SystemExit as e:
                status = e.code
        return status, out.getvalue(), err.getvalue()

    def add(self, serial=SERIAL, name="Kitchen"):
        status, out, err = self.run_tool("add", serial, name)
        self.assertEqual(status, 0, err)
        return re.search(r"code: (\S+)", out).group(1)

    def record(self, serial=SERIAL):
        return devices.load(self.file)[serial]

    def set(self, **changes):
        records = devices.load(self.file)
        records[SERIAL].update(changes)
        devices.save(self.file, records)


class Add(Case):
    def test_new_device(self):
        code = self.add()
        self.assertRegex(code, r"^[a-hjkm-np-z]{10}$")
        r = self.record()
        self.assertEqual((r["name"], r["state"], r["first_used"], r["account"]),
                         ("Kitchen", "waiting", "", False))
        self.assertTrue(devices.code_matches(r["code"], code))
        self.assertFalse(devices.code_matches(r["code"], "aaaaaaaaaa"))
        with open(self.file) as f:
            self.assertNotIn(code, f.read())
        self.assertEqual(stat.S_IMODE(os.stat(self.file).st_mode), 0o600)
        self.assertEqual(self.calls, [])

    def test_codes_differ(self):
        self.assertNotEqual(self.add("aaaaaaaa", "One"), self.add("bbbbbbbb", "Two"))

    def test_serial_is_normalised_and_unique(self):
        self.add("00000000A1B2C3D4")
        status, _, err = self.run_tool("add", SERIAL, "Other")
        self.assertEqual(status, 1)
        self.assertIn("already", err)
        self.assertEqual(self.record()["name"], "Kitchen")

    def test_bad_input(self):
        for serial in ["", "xyz", "a1b2", "a" * 33, "a1b2c3d4 "]:
            self.assertNotEqual(self.run_tool("add", serial, "n")[0], 0, serial)
        for name in ["", " x", "x ", "a\nb", 'a"b', "a\\b", "x" * 33, "café"]:
            self.assertNotEqual(self.run_tool("add", SERIAL, name)[0], 0, repr(name))
        self.assertFalse(os.path.exists(self.file))

    def test_names_are_unique(self):
        self.add()
        self.assertEqual(self.run_tool("add", "bbbbbbbb", "kitchen")[0], 1)


class Invite(Case):
    def invite(self, name="Alice"):
        status, out, err = self.run_tool("invite", name)
        self.assertEqual(status, 0, err)
        return re.search(r"invite code: ([0-9a-f]{8})-([a-hjkm-np-z]{10})$", out, re.M).groups()

    def test_makes_serial_and_code(self):
        serial, code = self.invite()
        r = self.record(serial)
        self.assertEqual((r["name"], r["state"], r["account"]), ("Alice", "waiting", False))
        self.assertTrue(devices.code_matches(r["code"], code))
        with open(self.file) as f:
            self.assertNotIn(code, f.read())
        self.assertEqual(self.calls, [])

    def test_invites_differ(self):
        self.assertNotEqual(self.invite("One"), self.invite("Two"))

    def test_name_is_unique_and_checked(self):
        self.invite()
        self.assertEqual(self.run_tool("invite", "alice")[0], 1)
        self.assertEqual(len(devices.load(self.file)), 1)
        self.assertNotEqual(self.run_tool("invite", 'a"b')[0], 0)

    def test_serial_never_reused(self):
        serial, _ = self.invite()
        draws = iter([bytes.fromhex(serial).hex(), "11223344"])
        original = devices.secrets.token_hex
        devices.secrets.token_hex = lambda n: next(draws)
        try:
            self.assertEqual(devices.new_serial(devices.load(self.file)), "11223344")
        finally:
            devices.secrets.token_hex = original

    def test_revoke_and_reopen_use_the_serial(self):
        serial, _ = self.invite()
        status, out, _ = self.run_tool("reopen", serial)
        self.assertEqual(status, 0)
        self.assertIn("activation code:", out)
        self.assertEqual(self.run_tool("revoke", serial)[0], 0)
        self.assertEqual(self.record(serial)["state"], "revoked")


class Manage(Case):
    def test_list_shows_no_codes_or_hashes(self):
        code = self.add()
        status, out, _ = self.run_tool("list")
        self.assertEqual(status, 0)
        self.assertIn(SERIAL, out)
        self.assertIn("Kitchen", out)
        self.assertIn("waiting", out)
        self.assertNotIn(code, out)
        self.assertNotIn(self.record()["code"], out)

    def test_rename(self):
        self.add()
        self.assertEqual(self.run_tool("rename", SERIAL, "Front desk")[0], 0)
        self.assertEqual(self.record()["name"], "Front desk")
        self.assertEqual(self.run_tool("rename", "bbbbbbbb", "x")[0], 1)

    def test_revoke_without_an_account(self):
        self.add()
        self.assertEqual(self.run_tool("revoke", SERIAL)[0], 0)
        self.assertEqual((self.record()["state"], self.record()["code"]), ("revoked", ""))
        self.assertEqual(self.calls, [])

    def test_revoke_removes_the_account(self):
        self.add()
        self.set(state="active", account=True, code="")
        self.assertEqual(self.run_tool("revoke", SERIAL)[0], 0)
        self.assertEqual(self.calls, ["rm %s@203.0.113.5" % SERIAL, "ul rm %s" % SERIAL])
        self.assertEqual((self.record()["state"], self.record()["account"]), ("revoked", False))

    def test_revoke_that_cannot_remove_the_account_says_so(self):
        self.add()
        self.set(state="active", account=True, code="")
        self.fail = {"rm"}
        status, _, err = self.run_tool("revoke", SERIAL)
        self.assertEqual(status, 1)
        self.assertIn("NOT removed", err)
        # enrolment is refused anyway, and a later revoke tries again
        self.assertEqual((self.record()["state"], self.record()["account"]), ("revoked", True))
        self.fail = set()
        self.assertEqual(self.run_tool("revoke", SERIAL)[0], 0)
        self.assertFalse(self.record()["account"])

    def test_not_registered_is_not_a_failure(self):
        self.add()
        self.set(state="active", account=True)
        self.fail = {"ul"}
        self.assertEqual(self.run_tool("revoke", SERIAL)[0], 0)

    def test_reopen_gives_a_new_code(self):
        old = self.add()
        self.set(state="revoked", code="", first_used="2026-01-02T03:04:05Z")
        status, out, _ = self.run_tool("reopen", SERIAL)
        self.assertEqual(status, 0)
        new = re.search(r"code: (\S+)", out).group(1)
        r = self.record()
        self.assertEqual((r["state"], r["first_used"]), ("waiting", ""))
        self.assertTrue(devices.code_matches(r["code"], new))
        self.assertFalse(devices.code_matches(r["code"], old))

    def test_reopen_active_device_revokes_first(self):
        self.add()
        self.set(state="active", account=True)
        self.assertEqual(self.run_tool("reopen", SERIAL)[0], 0)
        self.assertEqual(self.calls[0], "rm %s@203.0.113.5" % SERIAL)
        self.calls.clear()
        self.set(state="active", account=True)
        self.fail = {"rm"}
        status, out, _ = self.run_tool("reopen", SERIAL)
        self.assertEqual(status, 1)
        self.assertNotIn("code:", out)

    def test_domain_needed_to_remove_an_account(self):
        self.add()
        self.set(state="active", account=True)
        os.environ.pop("ENROL_SIP_DOMAIN", None)
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(devices.main(["--file", self.file, "revoke", SERIAL],
                                          kamctl=self.kamctl), 1)
        self.assertEqual(self.calls, [])


class File(Case):
    def test_it_is_lua(self):
        self.add()
        self.add("bbbbbbbb", "Reception (2nd floor)")
        lua = shutil.which("lua5.4")
        self.assertIsNotNone(lua, "the test image has Lua")
        script = ('local t = dofile(arg[1]); local d = t.devices.bbbbbbbb or t.devices["bbbbbbbb"];'
                  'print(d.name, d.state, #d.first_used, d.account)')
        path = os.path.join(self.dir.name, "check.lua")
        with open(path, "w") as f:
            f.write(script)
        out = subprocess.run([lua, path, self.file], capture_output=True, text=True, check=True)
        self.assertEqual(out.stdout, "Reception (2nd floor)\twaiting\t0\tfalse\n")

    def test_first_use_time_survives(self):
        self.add()
        self.set(first_used="2026-01-02T03:04:05Z")
        self.assertEqual(self.record()["first_used"], "2026-01-02T03:04:05Z")
        self.assertEqual(self.run_tool("rename", SERIAL, "Hall")[0], 0)
        self.assertEqual(self.record()["first_used"], "2026-01-02T03:04:05Z")

    def test_missing_file_is_empty(self):
        self.assertEqual(devices.load(self.file), {})

    def test_damaged_file_is_never_overwritten_or_run(self):
        for text in ["", "return {", 'os.execute("id")', "return { devices = {} }\nx=1\n"]:
            with open(self.file, "w") as f:
                f.write(text)
            self.assertEqual(self.run_tool("add", SERIAL, "n")[0], 1, text)
            with open(self.file) as f:
                self.assertEqual(f.read(), text)


if __name__ == "__main__":
    unittest.main()
