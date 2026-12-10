import unittest

import sip_logins
from test_enrol import DOMAIN
from test_service import Served

OTHER = "other.test"


def table(accounts, domain=DOMAIN, columns=("id", "username", "domain", "password", "ha1")):
    """What `kamctl db show subscriber` prints for these {user: password}."""
    rows = [" | ".join(columns)]
    for i, (user, password) in enumerate(accounts.items(), 1):
        values = {"id": str(i), "username": user, "domain": domain, "password": password,
                  "ha1": sip_logins.ha1(user, domain, password)}
        rows.append(" | ".join(values[c] for c in columns))
    return "\n".join("| %s |" % r for r in rows) + "\n"


class Parse(unittest.TestCase):
    def test_bordered_table(self):
        text = ("+----+----------+-------------+----------------------------------+\n"
                "| id | username | domain      | ha1                              |\n"
                "+----+----------+-------------+----------------------------------+\n"
                "|  1 | alice    | %s | %s |\n"
                "|  2 | bob      | other.test  | %s |\n"
                "+----+----------+-------------+----------------------------------+\n"
                % (DOMAIN, "a" * 32, "b" * 32))
        self.assertEqual(sip_logins.parse_ha1(text, DOMAIN), {"alice": "a" * 32})

    def test_tab_separated(self):
        text = "id\tusername\tdomain\tha1\n1\tAlice\t%s\t%s\n" % (DOMAIN, "A" * 32)
        self.assertEqual(sip_logins.parse_ha1(text, DOMAIN), {"alice": "a" * 32})

    def test_a_bad_hash_is_skipped(self):
        text = "| id | username | domain | ha1 |\n| 1 | alice | %s | nothex |\n" % DOMAIN
        self.assertEqual(sip_logins.parse_ha1(text, DOMAIN), {})

    def test_not_the_expected_output(self):
        for text in ["", "ERROR: no database", "| id | username | domain |\n| 1 | a | b |\n"]:
            with self.assertRaises(ValueError):
                sip_logins.parse_ha1(text, DOMAIN)


class Check(unittest.TestCase):
    def setUp(self):
        self.now = [0.0]
        self.runs = 0
        self.text = table({"alice": "secret", "bob": "hunter2"})
        self.works = True
        self.logins = sip_logins.SipLogins(DOMAIN, run=self.kamctl, clock=lambda: self.now[0])

    def kamctl(self, args):
        self.runs += 1
        assert args == ["db", "show", "subscriber"]
        return self.works, self.text

    def test_good_and_bad(self):
        self.assertTrue(self.logins.check("alice", "secret"))
        self.assertTrue(self.logins.check("ALICE", "secret"))
        self.assertTrue(self.logins.check("bob", "hunter2"))
        self.assertFalse(self.logins.check("alice", "hunter2"))
        self.assertFalse(self.logins.check("nobody", "secret"))

    def test_other_domains_are_not_accepted(self):
        self.text = table({"carol": "pw"}, domain=OTHER)
        self.assertFalse(self.logins.check("carol", "pw"))

    def test_malformed_input_is_refused_without_asking_kamctl(self):
        for user, password in [("", "x"), ("a b", "x"), ("alice", ""), ("alice", "x" * 65),
                               ("alice", "café"), ("alice", "a\nb"), (None, "x"),
                               ("alice", None), ("a" * 65, "x"), ("al'ice", "x")]:
            self.assertFalse(self.logins.check(user, password), repr((user, password)))
        self.assertEqual(self.runs, 0)

    def test_the_table_is_kept_for_a_while(self):
        for _ in range(50):
            self.assertTrue(self.logins.check("alice", "secret"))
        self.assertEqual(self.runs, 1)
        self.now[0] += sip_logins.CACHE_SECONDS + 1
        self.assertTrue(self.logins.check("alice", "secret"))
        self.assertEqual(self.runs, 2)

    def test_a_new_account_is_found_after_a_few_seconds(self):
        self.assertFalse(self.logins.check("carol", "pw"))   # loads the table
        self.text = table({"alice": "secret", "carol": "pw"})
        self.assertFalse(self.logins.check("carol", "pw"))   # too soon to look again
        self.now[0] += sip_logins.RELOAD_SECONDS
        self.assertTrue(self.logins.check("carol", "pw"))

    def test_a_changed_password_is_noticed(self):
        self.assertTrue(self.logins.check("alice", "secret"))
        self.text = table({"alice": "new password"})
        self.now[0] += sip_logins.RELOAD_SECONDS
        self.assertTrue(self.logins.check("alice", "new password"))
        self.assertFalse(self.logins.check("alice", "secret"))

    def test_wrong_guesses_do_not_flood_kamctl(self):
        self.assertFalse(self.logins.check("alice", "x"))
        for i in range(100):
            self.assertFalse(self.logins.check("alice", "guess%d" % i))
        self.assertEqual(self.runs, 1)

    def test_unavailable(self):
        self.works = False
        with self.assertRaises(sip_logins.Unavailable):
            self.logins.check("alice", "secret")
        self.works, self.text = True, "ERROR"
        with self.assertRaises(sip_logins.Unavailable):
            self.logins.check("alice", "secret")


class Served_(Served):
    """The peer list check through the web service."""

    def setUp(self):
        super().setUp()
        self.runs = 0
        self.table = table({"alice": "secret", "bob": "hunter2"})
        self.kamctl_works = True
        self.server.sip = sip_logins.SipLogins(DOMAIN, run=self.run_kamctl,
                                               clock=lambda: self.seconds)

    def run_kamctl(self, args):
        self.runs += 1
        return self.kamctl_works, self.table

    def test_a_sip_login_gets_the_list(self):
        self.assertEqual(self.auth("alice", "secret").status, 200)
        self.assertEqual(self.auth("Bob", "hunter2").status, 200)
        self.assertNotIn("secret", self.log.getvalue())
        self.assertNotIn("hunter2", self.log.getvalue())

    def test_wrong_unknown_and_odd_logins_are_refused(self):
        for i, (user, password) in enumerate([("alice", "wrong"), ("nobody", "secret"),
                                              ("alice", ""), ("", ""), ("al ice", "secret")]):
            response = self.auth(user, password, address="203.0.113.%d" % i)
            self.assertEqual(response.status, 401, (user, password))
            self.assertTrue(response.getheader("WWW-Authenticate").startswith("Basic"))

    def test_a_device_may_use_its_sip_login_too(self):
        reply = self.enrol()[1]
        self.table = table({"alice": "secret", SERIAL_USER: reply["sip_password"]})
        self.assertEqual(self.auth(SERIAL_USER, reply["list_password"]).status, 200)  # its list login
        self.assertEqual(self.auth(SERIAL_USER, reply["sip_password"]).status, 200)   # its SIP login
        self.assertEqual(self.auth(SERIAL_USER, "wrong").status, 401)

    def test_guessing_a_sip_password_is_slowed(self):
        for _ in range(5):
            self.assertEqual(self.auth("alice", "wrong", "203.0.113.2").status, 401)
        self.assertEqual(self.auth("alice", "secret", "203.0.113.2").status, 429)
        self.assertEqual(self.auth("alice", "secret").status, 200)  # the owner, elsewhere

    def test_kamailio_unreachable_is_not_a_refusal(self):
        self.kamctl_works = False
        self.assertEqual(self.auth("alice", "secret").status, 503)

    def test_fetching_does_not_ask_kamctl_every_time(self):
        for _ in range(30):
            self.assertEqual(self.auth("alice", "secret").status, 200)
        self.assertEqual(self.runs, 1)

    def test_without_the_check_only_devices_get_in(self):
        self.server.sip = None
        self.assertEqual(self.auth("alice", "secret").status, 401)


from test_devices import SERIAL as SERIAL_USER  # a device's serial is its SIP user name

if __name__ == "__main__":
    unittest.main()
