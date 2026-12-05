"""Enrolment: what happens when a device asks (softphone/ENROLLMENT.md §4).

The web connection and the limits per source address are not here.
"""
import datetime
import hashlib
import hmac
import re
import secrets
import string

import devices

CODE = re.compile("[%s]{%d}" % (devices.LETTERS, devices.CODE_LENGTH))
PASSWORD_ALPHABET = string.ascii_lowercase + string.digits
PASSWORD_LENGTH = 24
CODE_LIFETIME = datetime.timedelta(hours=24)  # from its first use
TIME = "%Y-%m-%dT%H:%M:%SZ"
# compared against when there is nothing to compare, so that an unknown serial
# takes as long as a wrong code
NOTHING = devices.hash_code("nothing")


class Refused(Exception):
    """Unknown serial, wrong, used or expired code: the caller is not told which."""


class Unavailable(Exception):
    """The account could not be made now; the same request may be sent again."""


def _serial(serial):
    if isinstance(serial, str) and devices.SERIAL.fullmatch(serial.lower()):
        return serial.lower()
    raise Refused()


def _generate():
    return "".join(secrets.choice(PASSWORD_ALPHABET) for _ in range(PASSWORD_LENGTH))


def _list_hash(password):
    # random and long, so a plain hash is enough: it is checked at every fetch
    return hashlib.sha256(password.encode()).hexdigest()


class Service:
    def __init__(self, path, domain, kamctl=devices.run_kamctl, clock=None):
        self.path = path
        self.domain = domain
        self.kamctl = kamctl
        self.clock = clock or (lambda: datetime.datetime.now(datetime.timezone.utc))

    def enrol(self, serial, code):
        """The device's name, new SIP login and new peer list login."""
        serial = _serial(serial)
        if not isinstance(code, str) or not CODE.fullmatch(code):
            raise Refused()
        with devices.locked(self.path):
            records = devices.load(self.path)
            record = records.get(serial)
            usable = record is not None and record["state"] == "waiting"
            matches = devices.code_matches(record["code"] if usable else NOTHING, code)
            now = self.clock()
            if not (usable and matches) or self._expired(record, now):
                raise Refused()
            password = _generate()
            list_password = _generate()
            record["list"] = _list_hash(list_password)
            record["first_used"] = record["first_used"] or now.strftime(TIME)
            record["updated"] = now.strftime(TIME)
            record["secret"] = devices.hash_code(password)
            record["account"] = True
            # saved first: from here on, revoke must remove the account
            devices.save(self.path, records)
            account = "%s@%s" % (serial, self.domain)
            if not (self.kamctl(["add", account, password])
                    or self.kamctl(["passwd", account, password])):
                raise Unavailable()
            return {"name": record["name"], "sip_username": serial, "sip_password": password,
                    "list_user": serial, "list_password": list_password}

    def confirm(self, serial, password):
        """The device has saved its login: the code stops working."""
        serial = _serial(serial)
        if not isinstance(password, str) or len(password) != PASSWORD_LENGTH:
            raise Refused()
        with devices.locked(self.path):
            records = devices.load(self.path)
            record = records.get(serial)
            known = record is not None and record["state"] != "revoked" and record["secret"]
            expected = record["secret"] if known else NOTHING
            if not (devices.code_matches(expected, password) and known):
                raise Refused()
            if record["state"] == "waiting":
                record.update(state="active", code="", first_used="",
                              updated=self.clock().strftime(TIME))
                devices.save(self.path, records)

    def list_login(self, serial, password):
        """Refused unless this is the device's peer list login."""
        serial = _serial(serial)
        if not isinstance(password, str):
            raise Refused()
        with devices.locked(self.path):
            record = devices.load(self.path).get(serial)
        known = record is not None and record["state"] != "revoked" and record["list"]
        expected = record["list"] if known else _list_hash("nothing")
        if not (hmac.compare_digest(expected, _list_hash(password)) and known):
            raise Refused()

    @staticmethod
    def _expired(record, now):
        if not record["first_used"]:
            return False
        first = datetime.datetime.strptime(record["first_used"], TIME)
        return now - first.replace(tzinfo=datetime.timezone.utc) > CODE_LIFETIME
