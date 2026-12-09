#!/usr/bin/env python3
"""Device records for enrolment (softphone/ENROLLMENT.md). Run as root on the
SIP server:

    devices.py add SERIAL NAME      new device; prints its activation code
    devices.py invite NAME          new app user: makes the serial too; prints an
                                    invite code, ID-CODE (the app sends the two parts)
    devices.py list
    devices.py rename SERIAL NAME
    devices.py revoke SERIAL        remove its account and refuse enrolment
    devices.py reopen SERIAL        new code, for a reset or recovered device
"""
import argparse
import contextlib
import datetime
import fcntl
import hashlib
import hmac
import os
import re
import secrets
import subprocess
import sys
import tempfile

LETTERS = "abcdefghjkmnpqrstuvwxyz"  # no i, l, o
CODE_LENGTH = 10
ROUNDS = 200000
STATES = ("waiting", "active", "revoked")
SERIAL = re.compile(r"[0-9a-f]{8,32}")
# printable ASCII without " and \, so the file needs no escaping
NAME = re.compile(r"[!#-\[\]-~](?:[ !#-\[\]-~]{0,30}[!#-\[\]-~])?")
RECORD = re.compile(
    r'    \["([0-9a-f]{8,32})"\] = \{ name = "([^"\\]+)", state = "(%s)", code = "([0-9a-f$]*)", '
    r'first_used = "([0-9TZ:-]*)", secret = "([0-9a-f$]*)", list = "([0-9a-f]*)", account = (true|false), updated = "([0-9TZ:-]+)" \},'
    % "|".join(STATES))
HEAD = ["return {", "  devices = {"]
TAIL = ["  },", "}"]


class Problem(Exception):
    pass


def hash_code(code, salt=None):
    salt = salt or secrets.token_bytes(16)
    digest = hashlib.pbkdf2_hmac("sha256", code.encode(), salt, ROUNDS)
    return salt.hex() + "$" + digest.hex()


def code_matches(stored, code):
    if "$" not in stored:
        return False
    salt = bytes.fromhex(stored.split("$")[0])
    return hmac.compare_digest(hash_code(code, salt), stored)


def load(path):
    """The records by serial. The file is parsed, never executed."""
    try:
        with open(path, encoding="ascii") as f:
            lines = f.read().split("\n")
    except FileNotFoundError:
        return {}
    except UnicodeError:
        raise Problem("%s is damaged" % path) from None
    if lines[:2] != HEAD or lines[-3:] != TAIL + [""]:
        raise Problem("%s is damaged" % path)
    records = {}
    for line in lines[2:-3]:
        match = RECORD.fullmatch(line)
        if not match:
            raise Problem("%s is damaged: %r" % (path, line[:40]))
        serial, name, state, code, first_used, secret, listed, account, updated = match.groups()
        records[serial] = {"name": name, "state": state, "code": code, "first_used": first_used,
                           "secret": secret, "list": listed,
                           "account": account == "true", "updated": updated}
    return records


def save(path, records):
    """Replace the file in one step, readable by its owner only."""
    lines = list(HEAD)
    for serial in sorted(records):
        r = records[serial]
        line = ('    ["%s"] = { name = "%s", state = "%s", code = "%s", first_used = "%s", '
                'secret = "%s", list = "%s", account = %s, updated = "%s" },'
                % (serial, r["name"], r["state"], r["code"], r["first_used"], r["secret"], r["list"],
                   "true" if r["account"] else "false", r["updated"]))
        if not RECORD.fullmatch(line):
            raise Problem("refusing to write a record that could not be read back")
        lines.append(line)
    fd, temp = tempfile.mkstemp(dir=os.path.dirname(path) or ".", prefix=".devices-")
    try:
        with os.fdopen(fd, "w", encoding="ascii") as f:
            f.write("\n".join(lines + TAIL) + "\n")
            f.flush()
            os.fsync(f.fileno())
        os.replace(temp, path)
    except BaseException:
        os.unlink(temp)
        raise


@contextlib.contextmanager
def locked(path):
    """One writer at a time."""
    with open(path + ".lock", "a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        yield


def now():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def succeeded(args, status, output):
    # removing an account that is not there leaves what was wanted
    return status == 0 or (args[0] == "rm" and "non-existent user" in output)


def run_kamctl(args):
    try:
        result = subprocess.run(["kamctl", *args], capture_output=True, text=True,
                                errors="replace", timeout=20)
    except (OSError, subprocess.SubprocessError):
        return False
    return succeeded(args, result.returncode, result.stdout + result.stderr)


def find(records, serial):
    if serial not in records:
        raise Problem("no device with serial %s" % serial)
    return records[serial]


def check_name(records, serial, name):
    if any(r["name"].lower() == name.lower() for s, r in records.items() if s != serial):
        raise Problem("another device is already called %s" % name)


def new_serial(records):
    """An unused serial for an invite: 8 hex digits, the user name of the account."""
    while True:
        serial = secrets.token_hex(4)
        if serial not in records:
            return serial


def new_code(record):
    code = "".join(secrets.choice(LETTERS) for _ in range(CODE_LENGTH))
    record.update(code=hash_code(code), state="waiting", first_used="", secret="", list="")
    return code


def remove_account(serial, record, domain, kamctl):
    """False if the account may still exist."""
    if not record["account"]:
        return True
    if not domain:
        raise Problem("give the SIP domain: --domain or ENROL_SIP_DOMAIN")
    removed = kamctl(["rm", "%s@%s" % (serial, domain)])
    kamctl(["ul", "rm", serial])  # fails when not registered: that is fine
    if removed:
        record["account"] = False
    return removed


def command(args, kamctl):
    records = load(args.file)
    if args.command == "list":
        for serial in sorted(records):
            r = records[serial]
            print("%-32s %-8s %s  %s" % (serial, r["state"], r["updated"], r["name"]))
        return 0

    serial = None if args.command == "invite" else args.serial
    code = None
    status = 0
    if args.command == "invite":
        serial = new_serial(records)
        check_name(records, serial, args.name)
        records[serial] = {"name": args.name, "account": False}
        code = new_code(records[serial])
    elif args.command == "add":
        if serial in records:
            raise Problem("serial %s is already known: use reopen or rename" % serial)
        check_name(records, serial, args.name)
        records[serial] = {"name": args.name, "account": False}
        code = new_code(records[serial])
    elif args.command == "rename":
        record = find(records, serial)
        check_name(records, serial, args.name)
        record["name"] = args.name
    else:
        record = find(records, serial)
        removed = remove_account(serial, record, args.domain, kamctl)
        if args.command == "reopen" and removed:
            code = new_code(record)
        else:
            record.update(state="revoked", code="", first_used="", secret="", list="")
        if not removed:
            print("The SIP account was NOT removed (kamctl failed). Run revoke again.",
                  file=sys.stderr)
            status = 1
    records[serial]["updated"] = now()
    save(args.file, records)
    if code:
        # shown once: only its hash is kept
        if args.command == "invite":
            print("name: %s\ninvite code: %s-%s" % (records[serial]["name"], serial, code))
        else:
            print("serial: %s\nname: %s\nactivation code: %s"
                  % (serial, records[serial]["name"], code))
    return status


def serial_type(text):
    serial = text.lower()
    if not SERIAL.fullmatch(serial):
        raise argparse.ArgumentTypeError("a serial is 8 to 32 hex digits")
    return serial


def name_type(text):
    if not NAME.fullmatch(text):
        raise argparse.ArgumentTypeError(
            'a name is 1 to 32 plain characters, without " or \\ or outer spaces')
    return text


def main(argv=None, kamctl=run_kamctl):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--file", default="/var/lib/softphone-enrol/devices.lua")
    parser.add_argument("--domain", default=os.environ.get("ENROL_SIP_DOMAIN"),
                        help="SIP domain of the accounts")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("list")
    commands.add_parser("invite").add_argument("name", type=name_type)
    for name in ("add", "rename", "revoke", "reopen"):
        sub = commands.add_parser(name)
        sub.add_argument("serial", type=serial_type)
        if name in ("add", "rename"):
            sub.add_argument("name", type=name_type)
    args = parser.parse_args(argv)
    try:
        os.makedirs(os.path.dirname(args.file) or ".", mode=0o700, exist_ok=True)
        with locked(args.file):
            return command(args, kamctl)
    except (Problem, OSError) as e:
        print("devices: %s" % e, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
