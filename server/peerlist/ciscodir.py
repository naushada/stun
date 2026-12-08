#!/usr/bin/env python3
"""Write the Cisco phone's directory from the peer list.

Reads peers.txt (written by peerlist.py: lines like `sip:bob@host:5080 Bob`) and
writes a CiscoIPPhoneDirectory with one entry per registered user, for the
Directories menu of the 7900 series (docs/cisco-7941/DIRECTORY.md). The phone
dials the Telephone value, which is the bare user name: it adds the server
domain itself. No address is published. Whatever the input holds, the output is
a well-formed directory, empty when nothing usable was read, never an error page.
"""
import argparse
import os
import re
import sys
import tempfile
import unicodedata
from xml.sax.saxutils import escape

# the same rule as peerlist.py
LINE = re.compile(r"sip:([A-Za-z0-9._+-]{1,64})@\S+(?: (.*))?")
LIMIT = 32        # entries on one page of a Cisco directory (7900 series XML objects)
NAME_LIMIT = 32   # characters of a name; the screen shows about 24
TITLE = "Registered users"
PROMPT = "Select a user to call"
# a web address the phone can fetch: no spaces, quotes or angle brackets
WEB_ADDRESS = re.compile(r"https?://[A-Za-z0-9.-]+(?::[0-9]{1,5})?(?:/[^\s\x00-\x1f\x7f<>\"]*)?")


def _clean(name):
    """Printable characters only, so the XML stays valid, and trimmed."""
    kept = "".join(c for c in name if unicodedata.category(c) not in ("Cc", "Cs", "Cn", "Co"))
    return kept.strip()[:NAME_LIMIT].strip()


def entries(text, exclude=()):
    """[(name, user)] in the order of the list, each user once, at most LIMIT."""
    if not isinstance(text, str):
        return []
    found, seen = [], set()
    for line in text.split("\n"):
        match = LINE.fullmatch(line.rstrip("\r"))
        if not match:
            continue
        user = match[1]
        if user in seen or user in exclude:
            continue
        seen.add(user)
        found.append((_clean(match[2] or "") or user, user))
        if len(found) == LIMIT:
            break
    return found


def directory(text, exclude=()):
    """The directory XML for a peer list (a string); empty when there is no one."""
    lines = ['<?xml version="1.0" encoding="UTF-8"?>',
             "<CiscoIPPhoneDirectory>",
             "  <Title>%s</Title>" % escape(TITLE),
             "  <Prompt>%s</Prompt>" % escape(PROMPT)]
    for name, user in entries(text, exclude):
        lines += ["  <DirectoryEntry>",
                  "    <Name>%s</Name>" % escape(name),
                  "    <Telephone>%s</Telephone>" % escape(user),
                  "  </DirectoryEntry>"]
    lines.append("</CiscoIPPhoneDirectory>")
    return "\n".join(lines) + "\n"


def menu(url):
    """The menu the phone's directory address returns: one item, the list at `url`.

    The Directories button fetches a CiscoIPPhoneMenu and adds its items to the
    built-in ones; selecting the item fetches the list. ValueError for an address
    that is not a plain web address, so nothing odd is ever published."""
    if not isinstance(url, str) or not WEB_ADDRESS.fullmatch(url):
        raise ValueError("not a web address: %r" % (url,))
    return "\n".join(['<?xml version="1.0" encoding="UTF-8"?>',
                      "<CiscoIPPhoneMenu>",
                      "  <Title>Directory</Title>",
                      "  <Prompt>Select</Prompt>",
                      "  <MenuItem>",
                      "    <Name>%s</Name>" % escape(TITLE),
                      "    <URL>%s</URL>" % escape(url),
                      "  </MenuItem>",
                      "</CiscoIPPhoneMenu>"]) + "\n"


def write_menu(path, url):
    write(path, menu(url))


def write(path, text):
    """Replace the file in one step, readable by the web server."""
    fd, temp = tempfile.mkstemp(dir=os.path.dirname(path) or ".", prefix=".users-")
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            os.fchmod(f.fileno(), 0o644)
            f.write(text)
        os.replace(temp, path)
    except BaseException:
        os.unlink(temp)
        raise


def update(src, dest, exclude=()):
    """False, with the directory emptied so no stale names are shown, on failure."""
    try:
        with open(src, encoding="utf-8") as f:
            text = f.read()
    except (OSError, UnicodeError) as e:
        print("ciscodir: %s" % e, file=sys.stderr)
        write(dest, directory(None))
        return False
    write(dest, directory(text, exclude))
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--in", dest="src", default="/var/lib/softphone-peers/peers.txt")
    parser.add_argument("--out", default="/var/lib/softphone-peers/users.xml")
    parser.add_argument("--exclude", action="append", default=[], metavar="USER",
                        help="leave this user out (the phone itself); repeatable")
    parser.add_argument("--menu-out", help="also write the menu the phone's directory "
                        "address returns, here (needs --menu-url)")
    parser.add_argument("--menu-url", help="where the phone fetches the list from")
    args = parser.parse_args()
    if bool(args.menu_out) != bool(args.menu_url):
        parser.error("--menu-out and --menu-url go together")
    if args.menu_out:
        try:
            write_menu(args.menu_out, args.menu_url)
        except ValueError as e:
            parser.error(str(e))
    return 0 if update(args.src, args.out, set(args.exclude)) else 1


if __name__ == "__main__":
    sys.exit(main())
