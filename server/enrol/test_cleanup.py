import builtins
import contextlib
import io
import os
import stat
import tempfile
import unittest
from unittest import mock

import cleanup
import devices

DOMAIN = "203.0.113.5"
SERIAL_A = "00000000a1b2c3d4"
SERIAL_B = "00000000b1b2c3d4"

TABLE = """+----+----------+-------------+----------+
| id | username | domain      | password |
+----+----------+-------------+----------+
|  1 | alice    | 203.0.113.5 | x        |
|  2 | bob      | 203.0.113.5 | x        |
|  3 | carol    | other.test  | x        |
|  4 | 00000000a1b2c3d4 | 203.0.113.5 | x |
|  5 | 00000000b1b2c3d4 | 203.0.113.5 | x |
+----+----------+-------------+----------+
"""


class Case(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.file = os.path.join(self.dir.name, "devices.lua")
        self.backups = os.path.join(self.dir.name, "backups")
        self.calls = []
        self.fail = set()
        self.listing = TABLE
        records = {}
        for serial, name in ((SERIAL_A, "Kitchen"), (SERIAL_B, "Hall")):
            records[serial] = {"name": name, "state": "active", "code": "", "first_used": "",
                               "secret": "", "list": "", "account": True, "updated": "2026-12-08T00:00:00Z"}
        devices.save(self.file, records)

    def tearDown(self):
        self.dir.cleanup()

    def kamctl(self, args):
        self.calls.append(" ".join(args))
        if args[:3] == ["db", "show", "subscriber"]:
            return self.listing is not None, self.listing or ""
        user = args[1].split("@")[0] if args[0] == "rm" else None
        return user not in self.fail, ""

    def run_tool(self, *args, typed=None):
        out, err = io.StringIO(), io.StringIO()
        base = ["--file", self.file, "--backup-dir", self.backups, "--domain", DOMAIN]
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            if typed is None:
                status = cleanup.main([*base, *args], run=self.kamctl)
            else:
                with mock.patch.object(builtins, "input", return_value=typed):
                    status = cleanup.main([*base, *args], run=self.kamctl)
        return status, out.getvalue(), err.getvalue()

    def removed(self):
        return [c.split()[1] for c in self.calls if c.startswith("rm ")]


class Parse(unittest.TestCase):
    def test_bordered_table(self):
        self.assertEqual(cleanup.parse_subscribers(TABLE)[:3],
                         [("alice", DOMAIN), ("bob", DOMAIN), ("carol", "other.test")])

    def test_tab_separated(self):
        text = "id\tusername\tdomain\tpassword\n1\talice\texample.test\tx\n"
        self.assertEqual(cleanup.parse_subscribers(text), [("alice", "example.test")])

    def test_column_order_is_taken_from_the_header(self):
        text = "domain\tusername\nexample.test\talice\n"
        self.assertEqual(cleanup.parse_subscribers(text), [("alice", "example.test")])

    def test_nothing_recognisable(self):
        with self.assertRaises(ValueError):
            cleanup.parse_subscribers("ERROR: cannot connect to the database\n")

    def test_empty_table(self):
        self.assertEqual(cleanup.parse_subscribers("| id | username | domain |\n"), [])


class DryRun(Case):
    def test_changes_nothing(self):
        status, out, _ = self.run_tool()
        self.assertEqual(status, 0)
        self.assertIn("dry run", out)
        self.assertIn("alice, bob", out)
        self.assertEqual(self.removed(), [])
        self.assertEqual(len(devices.load(self.file)), 2)
        self.assertFalse(os.path.exists(self.backups))

    def test_only_the_domain_asked_for(self):
        _, out, _ = self.run_tool()
        self.assertNotIn("carol", out)


class Delete(Case):
    def test_removes_the_accounts_of_the_domain_and_the_devices(self):
        status, out, _ = self.run_tool("--delete", "--yes")
        self.assertEqual(status, 0, out)
        self.assertEqual(sorted(self.removed()), sorted(
            ["alice@" + DOMAIN, "bob@" + DOMAIN, SERIAL_A + "@" + DOMAIN, SERIAL_B + "@" + DOMAIN]))
        self.assertNotIn("carol", " ".join(self.calls))     # another domain: untouched
        self.assertIn("ul rm alice", self.calls)             # and its registration
        self.assertEqual(devices.load(self.file), {})

    def test_backup_first_and_private(self):
        self.run_tool("--delete", "--yes")
        (name,) = os.listdir(self.backups)
        folder = os.path.join(self.backups, name)
        self.assertEqual(stat.S_IMODE(os.stat(folder).st_mode), 0o700)
        for f in ("devices.lua", "accounts.txt"):
            self.assertEqual(stat.S_IMODE(os.stat(os.path.join(folder, f)).st_mode), 0o600)
        with open(os.path.join(folder, "accounts.txt")) as f:
            self.assertIn("alice\n", f.read())
        self.assertEqual(len(devices.load(os.path.join(folder, "devices.lua"))), 2)

    def test_keep(self):
        status, _, _ = self.run_tool("--delete", "--yes", "--keep", "alice,%s" % SERIAL_A)
        self.assertEqual(status, 0)
        self.assertNotIn("alice@" + DOMAIN, self.removed())
        self.assertNotIn(SERIAL_A + "@" + DOMAIN, self.removed())
        self.assertEqual(list(devices.load(self.file)), [SERIAL_A])   # its device is kept too

    def test_keep_devices_revokes_them(self):
        self.run_tool("--delete", "--yes", "--keep-devices")
        records = devices.load(self.file)
        self.assertEqual(sorted(records), [SERIAL_A, SERIAL_B])
        for r in records.values():
            self.assertEqual((r["state"], r["account"], r["code"]), ("revoked", False, ""))

    def test_a_failure_keeps_that_record_and_says_so(self):
        self.fail = {SERIAL_A}
        status, out, err = self.run_tool("--delete", "--yes")
        self.assertEqual(status, 1)
        self.assertIn(SERIAL_A, err)
        self.assertEqual(list(devices.load(self.file)), [SERIAL_A])
        self.assertIn("alice", " ".join(self.removed()))             # the others went on

    def test_users_file(self):
        path = os.path.join(self.dir.name, "users.txt")
        with open(path, "w") as f:
            f.write("# test users\ndave\n\nerin\nbad user\n")
        self.listing = None                                        # kamctl could not list: not needed
        status, out, err = self.run_tool("--delete", "--yes", "--users-file", path)
        self.assertEqual(status, 0, err)
        self.assertEqual(sorted(self.removed())[:2], ["dave@" + DOMAIN, "erin@" + DOMAIN])
        self.assertIn("skipping", err)

    def test_nothing_to_do(self):
        self.listing = "| id | username | domain |\n"
        devices.save(self.file, {})
        status, out, _ = self.run_tool("--delete", "--yes")
        self.assertEqual((status, "Nothing to do." in out), (0, True))
        self.assertFalse(os.path.exists(self.backups))


class Confirm(Case):
    def test_wrong_answer_changes_nothing(self):
        status, out, _ = self.run_tool("--delete", typed="yes")
        self.assertEqual(status, 1)
        self.assertIn("nothing was changed", out)
        self.assertEqual(self.removed(), [])
        self.assertEqual(len(devices.load(self.file)), 2)

    def test_the_domain_typed_goes_on(self):
        status, _, _ = self.run_tool("--delete", typed=DOMAIN)
        self.assertEqual(status, 0)
        self.assertEqual(len(self.removed()), 4)

    def test_no_terminal_means_no(self):
        with mock.patch.object(builtins, "input", side_effect=EOFError):
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                status = cleanup.main(["--file", self.file, "--backup-dir", self.backups,
                                       "--domain", DOMAIN, "--delete"], run=self.kamctl)
        self.assertEqual(status, 1)
        self.assertEqual(self.removed(), [])


class Refusals(Case):
    def test_no_domain(self):
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.dict(os.environ, {}, clear=True), contextlib.redirect_stdout(out), \
                contextlib.redirect_stderr(err):
            status = cleanup.main(["--file", self.file], run=self.kamctl)
        self.assertEqual(status, 2)
        self.assertEqual(self.calls, [])

    def test_unreadable_listing_stops_before_anything_is_removed(self):
        self.listing = "ERROR: cannot connect to the database\n"
        status, _, err = self.run_tool("--delete", "--yes")
        self.assertEqual(status, 1)
        self.assertIn("--users-file", err)
        self.assertEqual(self.removed(), [])
        self.assertEqual(len(devices.load(self.file)), 2)

    def test_kamctl_that_cannot_list(self):
        self.listing = None
        status, _, err = self.run_tool("--delete", "--yes")
        self.assertEqual(status, 1)
        self.assertEqual(self.removed(), [])


if __name__ == "__main__":
    unittest.main()
