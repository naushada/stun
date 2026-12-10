"""Is this SIP user name and password good? For the peer list: a phone shows its SIP login
and gets the list, with no second password.

Kamailio keeps ha1 = md5(user:domain:password) for every account (what digest
authentication compares). It is read from `kamctl db show subscriber`, as cleanup.py does,
and kept for a short while: the phones ask often and the table is small. The password is
never stored or logged, only hashed to compare.
"""
import hashlib
import hmac
import re
import threading
import time

import cleanup

USER = re.compile(r"[a-z0-9._-]{1,64}")
PASSWORD_MAX = 64
CACHE_SECONDS = 30      # how long the account table is trusted
RELOAD_SECONDS = 5      # a wrong password reloads it (the account may be new), at most this often
HEX = re.compile(r"[0-9a-f]{32}")
# compared against when there is no such account, so that every answer takes the same time
NOTHING = hashlib.md5(b"nothing", usedforsecurity=False).hexdigest()


class Unavailable(Exception):
    """The account table could not be read now."""


def ha1(user, domain, password):
    return hashlib.md5(("%s:%s:%s" % (user, domain, password)).encode(),
                       usedforsecurity=False).hexdigest()


def parse_ha1(text, domain):
    """{user: ha1} of the accounts of one domain, from `kamctl db show subscriber`
    (a table with a header row, bordered with | or separated by tabs). ValueError if it is
    not that or has no ha1 column."""
    columns = None
    found = {}
    for line in text.splitlines():
        stripped = line.strip()
        if not stripped or set(stripped) <= set("+-|"):
            continue
        cells = [c.strip() for c in (stripped.strip("|").split("|") if "|" in stripped
                                     else stripped.split("\t"))]
        if columns is None:
            if "username" in cells and "domain" in cells and "ha1" in cells:
                columns = (cells.index("username"), cells.index("domain"), cells.index("ha1"))
            continue
        if len(cells) > max(columns) and cells[columns[1]] == domain:
            value = cells[columns[2]].lower()
            if HEX.fullmatch(value):
                found[cells[columns[0]].lower()] = value
    if columns is None:
        raise ValueError("no username, domain and ha1 columns in 'kamctl db show subscriber'")
    return found


class SipLogins:
    def __init__(self, domain, run=cleanup.run_kamctl_text, clock=time.monotonic):
        self.domain = domain
        self.run = run
        self.clock = clock
        self.lock = threading.Lock()
        self.table = {}
        self.loaded = None

    def _load(self):
        worked, text = self.run(["db", "show", "subscriber"])
        if not worked:
            raise Unavailable("kamctl failed")
        try:
            self.table = parse_ha1(text, self.domain)
        except ValueError as e:
            raise Unavailable(str(e))
        self.loaded = self.clock()

    def check(self, user, password):
        """True if this is a good SIP login of the domain. Unavailable if the table
        cannot be read."""
        if (not isinstance(user, str) or not isinstance(password, str)
                or not USER.fullmatch(user.lower())
                or not 0 < len(password) <= PASSWORD_MAX
                or not all(" " <= c <= "~" for c in password)):
            return False
        user = user.lower()
        with self.lock:
            now = self.clock()
            if self.loaded is None or now - self.loaded > CACHE_SECONDS:
                self._load()
            for attempt in (0, 1):
                stored = self.table.get(user)
                good = hmac.compare_digest(stored or NOTHING, ha1(user, self.domain, password))
                if good and stored:
                    return True
                # not found or wrong: the account may be new or the password changed since the
                # table was read; look again, but not more often than every few seconds
                if attempt == 0 and self.clock() - self.loaded >= RELOAD_SECONDS:
                    self._load()
                else:
                    break
            return False
