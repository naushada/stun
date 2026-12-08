#!/usr/bin/env python3
"""Remove SIP accounts and device records from this server: a clean slate for testing.

  cleanup.py --domain DOMAIN                 only shows what would be removed (a dry run)
  cleanup.py --domain DOMAIN --delete        asks you to type the domain, then removes
  cleanup.py --domain DOMAIN --delete --yes  no question (for scripts)

What it removes, for the accounts of DOMAIN only (other domains are never touched):
  - every Kamailio account (kamctl rm USER@DOMAIN) and its registration (kamctl ul rm USER),
    including accounts made by hand such as alice and bob;
  - every device record (devices.py list), unless --keep-devices.
Before it removes anything it saves a copy of the device records and the list of accounts
in a backup directory (readable by its owner only). The accounts' passwords are not saved:
a removed account has to be made again (kamctl add, or enrol the device again with
devices.py add / reopen).

  --keep USER        keep this account and the device with this serial (repeat or use commas)
  --keep-devices     keep the device records, as revoked: devices.py reopen gives a new code
  --users-file FILE  remove the user names in FILE (one per line) instead of asking Kamailio
"""
import argparse
import datetime
import os
import re
import shutil
import subprocess
import sys

import devices

USER = re.compile(r"[A-Za-z0-9._-]{1,64}")


def run_kamctl_text(args):
    """(worked, output) of one kamctl command."""
    try:
        result = subprocess.run(["kamctl", *args], capture_output=True, text=True,
                                errors="replace", timeout=30)
    except (OSError, subprocess.SubprocessError) as e:
        return False, str(e)
    text = result.stdout + result.stderr
    return devices.succeeded(args, result.returncode, text), result.stdout


def parse_subscribers(text):
    """(user, domain) pairs from `kamctl db show subscriber`, a table with a header row
    (bordered with | or separated by tabs). ValueError if it is not that."""
    columns = None
    rows = []
    for line in text.splitlines():
        stripped = line.strip()
        if not stripped or set(stripped) <= set("+-|"):
            continue
        cells = [c.strip() for c in (stripped.strip("|").split("|") if "|" in stripped
                                     else stripped.split("\t"))]
        if columns is None:
            if "username" in cells and "domain" in cells:
                columns = (cells.index("username"), cells.index("domain"))
            continue
        if len(cells) > max(columns):
            rows.append((cells[columns[0]], cells[columns[1]]))
    if columns is None:
        raise ValueError("not the output of 'kamctl db show subscriber'")
    return rows


def read_users_file(path):
    with open(path, encoding="utf-8") as f:
        return [line.strip() for line in f if line.strip() and not line.lstrip().startswith("#")]


def keep_list(values):
    return {u for value in values for u in value.split(",") if u}


def backup(directory, records_file, users):
    """Copies of what is about to go. Returns the directory made."""
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    target = os.path.join(directory, "cleanup-" + stamp)
    os.makedirs(target, mode=0o700, exist_ok=True)
    if os.path.exists(records_file):
        shutil.copy2(records_file, os.path.join(target, "devices.lua"))
        os.chmod(os.path.join(target, "devices.lua"), 0o600)
    path = os.path.join(target, "accounts.txt")
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        f.write("".join(user + "\n" for user in sorted(users)))
    return target


def plan(args, run):
    """(users to remove, records by serial, serials of records to handle). Problem if unsure."""
    if args.users_file:
        found = read_users_file(args.users_file)
    else:
        ok, text = run(["db", "show", "subscriber"])
        if not ok:
            raise devices.Problem("kamctl could not list the accounts; use --users-file")
        try:
            found = [u for u, d in parse_subscribers(text) if d == args.domain]
        except ValueError as e:
            raise devices.Problem("%s; use --users-file" % e) from None
    keep = keep_list(args.keep)
    users = []
    for user in found:
        if not USER.fullmatch(user):
            print("cleanup: skipping %r: not a plain user name" % user[:40], file=sys.stderr)
        elif user not in keep and user not in users:
            users.append(user)
    records = devices.load(args.file)
    return users, records, [s for s in sorted(records) if s not in keep]


def main(argv=None, run=run_kamctl_text):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--file", default="/var/lib/softphone-enrol/devices.lua")
    parser.add_argument("--domain", default=os.environ.get("ENROL_SIP_DOMAIN"),
                        help="SIP domain of the accounts to remove")
    parser.add_argument("--backup-dir", default="/var/lib/softphone-enrol/backups")
    parser.add_argument("--keep", action="append", default=[], metavar="USER")
    parser.add_argument("--keep-devices", action="store_true")
    parser.add_argument("--users-file")
    parser.add_argument("--delete", action="store_true", help="remove them (without it: a dry run)")
    parser.add_argument("--yes", action="store_true", help="do not ask for the domain to be typed")
    args = parser.parse_args(argv)
    if not args.domain:
        print("cleanup: give the SIP domain: --domain or ENROL_SIP_DOMAIN", file=sys.stderr)
        return 2
    try:
        os.makedirs(os.path.dirname(args.file) or ".", mode=0o700, exist_ok=True)
        with devices.locked(args.file):
            return clean(args, run)
    except (devices.Problem, OSError) as e:
        print("cleanup: %s" % e, file=sys.stderr)
        return 1


def clean(args, run):
    users, records, serials = plan(args, run)
    print("Domain: %s" % args.domain)
    print("Accounts to remove (%d): %s" % (len(users), ", ".join(users) or "none"))
    shown = "kept as revoked" if args.keep_devices else "removed"
    print("Device records %s (%d): %s" % (shown, len(serials), ", ".join(serials) or "none"))
    if args.keep:
        print("Kept: %s" % ", ".join(sorted(keep_list(args.keep))))
    if not users and not serials:
        print("Nothing to do.")
        return 0
    if not args.delete:
        print("\nThis was a dry run: nothing was changed. Run again with --delete to remove them.")
        return 0
    if not args.yes:
        try:
            answer = input("\nThis cannot be undone. Type the domain (%s) to go on: " % args.domain)
        except EOFError:
            answer = ""
        if answer.strip() != args.domain:
            print("Not confirmed: nothing was changed.")
            return 1

    saved = backup(args.backup_dir, args.file, users)
    print("Backup: %s" % saved)

    failed = []
    for user in users:
        worked = run(["rm", "%s@%s" % (user, args.domain)])[0]
        run(["ul", "rm", user])  # fails when not registered: that is fine
        print("  %-24s %s" % (user, "removed" if worked else "NOT REMOVED"))
        if not worked:
            failed.append(user)

    for serial in serials:
        if serial in failed:
            continue  # its account may still exist: keep the record
        if args.keep_devices:
            records[serial].update(state="revoked", code="", first_used="", secret="", list="",
                                   account=False, updated=devices.now())
        else:
            del records[serial]
    devices.save(args.file, records)

    print("\nRemoved %d of %d accounts." % (len(users) - len(failed), len(users)))
    if failed:
        print("Not removed (kamctl failed): %s. Run again." % ", ".join(failed), file=sys.stderr)
        return 1
    print("The peer list refreshes by itself; to refresh it now: "
          "sudo systemctl start softphone-peers.service")
    return 0


if __name__ == "__main__":
    sys.exit(main())
