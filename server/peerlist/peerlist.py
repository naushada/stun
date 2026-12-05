#!/usr/bin/env python3
"""Write the softphone's peer list from Kamailio's registrations.

Runs on the SIP server (see README.md). Only user names, and the names given to
enrolled devices, are published, never contact or network addresses.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile

USER = re.compile(r"[A-Za-z0-9._+-]{1,64}")
LIMIT = 500  # the most the softphone accepts
# a line of the enrolment records (../enrol/devices.py)
DEVICE = re.compile(r'\s*\["([0-9a-f]{8,32})"\] = \{ name = "([^"\\]+)", state = "(\w+)",.*')


def device_names(path):
    """Serial: name, of enrolled devices. Empty without enrolment."""
    try:
        with open(path, encoding="ascii") as f:
            found = [DEVICE.fullmatch(line.rstrip("\n")) for line in f]
    except (OSError, UnicodeError) as e:
        if not isinstance(e, FileNotFoundError):
            print("peerlist: no device names: %s" % e, file=sys.stderr)
        return {}
    return {m[1]: m[2] for m in found if m and m[3] != "revoked"}


def peer_list(dump, server, names=None):
    """The list for `kamctl ul show` output. ValueError if it is not that."""
    try:
        users = set()
        for domain in json.loads(dump)["result"]["Domains"]:
            for record in domain["Domain"]["AoRs"]:
                info = record["Info"]
                online = any(_current(c["Contact"].get("Expires"))
                             for c in info.get("Contacts", []))
                user = str(info["AoR"]).split("@")[0]
                if online and USER.fullmatch(user):
                    users.add(user)
    except (KeyError, TypeError, AttributeError) as e:
        raise ValueError("unexpected output from kamctl: %r" % e) from None
    names = names or {}
    peers = sorted(((names.get(u, u), u) for u in users), key=lambda p: (p[0].lower(), p[1]))
    return "".join("sip:%s@%s %s\n" % (u, server, name) for name, u in peers[:LIMIT])


def _current(expires):
    if isinstance(expires, int):
        return expires > 0
    return expires == "permanent"


def write(path, text):
    """Replace the file in one step, readable by the web server."""
    fd, temp = tempfile.mkstemp(dir=os.path.dirname(path) or ".", prefix=".peers-")
    try:
        with os.fdopen(fd, "w") as f:
            os.fchmod(f.fileno(), 0o644)
            f.write(text)
        os.replace(temp, path)
    except BaseException:
        os.unlink(temp)
        raise


def update(command, server, path, timeout=10, names=None):
    """False, with the list emptied so no stale names are shown, on failure."""
    try:
        result = subprocess.run(command, capture_output=True, text=True,
                                timeout=timeout, check=True)
        text = peer_list(result.stdout, server, names)
    except (OSError, subprocess.SubprocessError, ValueError) as e:
        print("peerlist: %s" % e, file=sys.stderr)
        write(path, "")
        return False
    write(path, text)
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--server", required=True, help="host:port that devices call through")
    parser.add_argument("--out", default="/var/lib/softphone-peers/peers.txt")
    parser.add_argument("--devices", default="/var/lib/softphone-enrol/devices.lua",
                        help="enrolment records, for device names")
    args = parser.parse_args()
    names = device_names(args.devices)
    return 0 if update(["kamctl", "ul", "show"], args.server, args.out, names=names) else 1


if __name__ == "__main__":
    sys.exit(main())
