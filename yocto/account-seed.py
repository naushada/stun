#!/usr/bin/env python3
"""Check a saved softphone login (account.lua) and print it for the card's boot partition.

  account-seed.py FILE          prints the file when it is a valid login, else exits with 1
  account-seed.py --name FILE   prints the device name in it (or "(no name)")

The file is the one the SIP client writes (/var/lib/softphone/account.lua), for example one
fetched with pull-account.sh. It is only read as text, never run as Lua, and it must be exactly
the format the client writes, with plain values:

  return {
    ["account"] = {
      ["confirmed"] = "yes",
      ["list_password"] = "...",
      ["name"] = "...",
      ["password"] = "...",
      ["username"] = "...",
    },
  }

The same rules are applied again on the device by softphone-account-seed (a shell script); the
test scripts/test-account-seed.sh checks that the two agree. The passwords are never printed
except as the file itself, which flash-sd.sh writes to the card.
"""
import re
import sys

MAX_BYTES = 2048
USER = re.compile(r"[A-Za-z0-9._+-]{1,64}")
SECRET = re.compile(r"[A-Za-z0-9]{8,64}")
KEYS = ("confirmed", "list_password", "name", "password", "username")
LINE = re.compile(r'    \["([a-z_]+)"\] = "([^"\\]*)",')


def printable(text):
    return all(" " <= c <= "~" for c in text)


def check(data):
    """The reason it is not valid, or None."""
    if len(data) > MAX_BYTES:
        return "the file is too long"
    try:
        text = data.decode("ascii")
    except UnicodeDecodeError:
        return "the file is not plain text"
    if any(not (" " <= c <= "~" or c == "\n") for c in text):
        return "the file has control characters"
    if not text.endswith("\n"):
        return "the file does not end with a new line"
    lines = text[:-1].split("\n")
    if len(lines) < 5 or lines[0] != "return {" or lines[1] != '  ["account"] = {':
        return "not the account file the client writes"
    if lines[-2:] != ["  },", "}"]:
        return "not the account file the client writes"
    seen = {}
    for line in lines[2:-2]:
        m = LINE.fullmatch(line)
        if not m or m.group(1) not in KEYS:
            return "an unexpected line in the account file"
        key, value = m.groups()
        if key in seen:
            return "%s is given twice" % key
        seen[key] = value
    if "username" not in seen or "password" not in seen:
        return "the file has no username and password"
    if not USER.fullmatch(seen["username"]):
        return "the username is not 1 to 64 of letters, digits and . _ + -"
    if not 1 <= len(seen["password"]) <= 64 or not printable(seen["password"]):
        return "the password is not 1 to 64 plain characters"
    if "list_password" in seen and not SECRET.fullmatch(seen["list_password"]):
        return "the list password is not 8 to 64 letters and digits"
    if "name" in seen and (not 1 <= len(seen["name"]) <= 32 or not printable(seen["name"]) or
                           seen["name"] != seen["name"].strip()):
        return "the device name is not 1 to 32 plain characters"
    if "confirmed" in seen and seen["confirmed"] not in ("yes", "no"):
        return "confirmed is not yes or no"
    return None


def main(argv):
    show_name = argv[:1] == ["--name"]
    args = argv[1:] if show_name else argv
    if len(args) != 1:
        sys.exit("usage: account-seed.py [--name] FILE")
    try:
        with open(args[0], "rb") as f:
            data = f.read(MAX_BYTES + 2)
    except OSError as e:
        sys.exit("cannot read %s: %s" % (args[0], e.strerror))
    problem = check(data)
    if problem:
        sys.exit("%s: %s" % (args[0], problem))
    text = data.decode("ascii")
    if show_name:
        m = re.search(r'\["name"\] = "([^"]*)"', text)
        print(m.group(1) if m else "(no name)")
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main(sys.argv[1:])
