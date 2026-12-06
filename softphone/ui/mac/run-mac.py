#!/usr/bin/env python3
"""Run the softphone screen on this Mac, with the SIP client on a Raspberry Pi.

    ./softphone-mac PI_ADDRESS SIP_SERVER [https://enrolment-server]

The screen runs with the Java runtime that comes with this folder (never one
from the system) and writes nothing outside it. The SIP client runs on the Pi
over ssh; this program connects the two programs' pipes, as softphone-launcher
does (softphone/launcher/README.md). No port is opened on this machine.

Peer list settings come from ~/.sip/peers.env if it exists. TRACE=1 prints the
protocol lines; logins and Wi-Fi passwords are hidden. Python 3 standard
library only. Ctrl-C stops everything. See docs/remote-ui.md.
"""
import asyncio
import os
import pathlib
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
JAVA = HERE / "runtime" / "bin" / "java"
HIDDEN = (b"ACCOUNT", b"ENROL", b"DEVICE", b"CONNECT")
SSH = ["ssh", "-T", "-o", "ConnectTimeout=10",
       "-o", "PreferredAuthentications=none,password,keyboard-interactive",
       "-o", "NumberOfPasswordPrompts=0"]


def read_env_file(path):
    values = {}
    try:
        for line in path.read_text().splitlines():
            line = line.strip()
            if line and not line.startswith("#") and "=" in line:
                key, _, value = line.partition("=")
                values[key.strip()] = value.strip().strip("'\"")
    except OSError:
        pass
    return values


def on_pi(pi, command):
    result = subprocess.run(SSH + [f"root@{pi}", command], capture_output=True, text=True, timeout=20)
    return result.stdout.strip() if result.returncode == 0 else None


async def pump(reader, write, arrow, trace):
    while True:
        line = await reader.readline()
        if not line:
            return
        if trace:
            word = line.split(b" ", 1)[0].strip()
            text = (word + b" ...") if word in HIDDEN else line.rstrip()
            print(f"{arrow} {text.decode(errors='replace')}", file=sys.stderr, flush=True)
        write(line)


def verify_bundle():
    """Every file listed in SHA256SUMS must be there and unchanged."""
    import hashlib
    sums = HERE / "SHA256SUMS"
    if not sums.exists():
        sys.exit("SHA256SUMS is missing: this folder is incomplete")
    for line in sums.read_text().splitlines():
        digest, _, name = line.partition("  ")
        path = HERE.parent / name
        if name.endswith("SHA256SUMS"):
            continue
        h = hashlib.sha256()
        try:
            with open(path, "rb") as f:
                for block in iter(lambda: f.read(1 << 20), b""):
                    h.update(block)
        except OSError:
            sys.exit(f"missing: {name}")
        if h.hexdigest() != digest:
            sys.exit(f"changed since it was built: {name}")


async def main(pi, sip, enrol):
    if not JAVA.exists():
        sys.exit(f"no Java runtime at {JAVA}: this folder is incomplete (see SHA256SUMS)")
    verify_bundle()
    serial = on_pi(pi, 'tr -d "\\0" < /proc/device-tree/serial-number')
    if not serial:
        sys.exit(f"cannot reach the Pi at {pi}")
    user = on_pi(pi, 'sed -n "s/.*\\"username\\"\\] *= *\\"\\(.*\\)\\".*/\\1/p" '
                     '/var/lib/softphone/account.lua 2>/dev/null | head -n 1')
    me = f"sip:{user or serial}@{sip}"
    print(f"Pi {pi}, serial {serial}, own address {me}", file=sys.stderr)

    env = {"PATH": "/usr/bin:/bin", "HOME": os.environ.get("HOME", "/"),
           "SOFTPHONE_SERIAL": serial, "SOFTPHONE_SELF": me,
           # The Wi-Fi helper also runs on the Pi: the screen starts this command.
           "SOFTPHONE_WIFI": " ".join(SSH + [f"root@{pi}", "wifi-helper"])}
    env.update({k: v for k, v in read_env_file(pathlib.Path.home() / ".sip" / "peers.env").items()
                if k.startswith("SOFTPHONE_PEERS_")})
    if enrol:
        env["SOFTPHONE_ENROL"] = enrol
    trace = bool(os.environ.get("TRACE"))

    remote = (f"env SIP_SERVER={sip} SIP_ACCOUNT_FILE=/var/lib/softphone/account.lua "
              "AUDIO_DEVICE=default sip-client -c /usr/share/stun/config/sip-device.lua -a control")
    client = await asyncio.create_subprocess_exec(
        *SSH, f"root@{pi}", remote, stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE)
    ui = await asyncio.create_subprocess_exec(
        str(JAVA), "--module-path", str(HERE / "fx"), "--add-modules", "javafx.controls",
        "--enable-native-access=javafx.graphics", f"-Djavafx.cachedir={HERE / 'cache'}",
        "-cp", str(HERE / "app"), "softphone.SoftphoneApp",
        stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE, env=env)

    # The two pipes of softphone-launcher: UI commands to the client, client events to the UI.
    up = asyncio.create_task(pump(ui.stdout, client.stdin.write, "->", trace))
    down = asyncio.create_task(pump(client.stdout, ui.stdin.write, "<-", trace))
    waits = {asyncio.create_task(ui.wait()), asyncio.create_task(client.wait())}
    await asyncio.wait(waits | {up, down}, return_when=asyncio.FIRST_COMPLETED)
    # The first to end is the signal to the other: end of file, then a stop.
    for p in (client, ui):
        try:
            p.stdin.close()
        except Exception:
            pass
    for p in (client, ui):
        try:
            await asyncio.wait_for(p.wait(), 8)
        except asyncio.TimeoutError:
            p.kill()
    up.cancel()
    down.cancel()


if __name__ == "__main__":
    if len(sys.argv) not in (3, 4):
        print(__doc__, file=sys.stderr)
        sys.exit(2)
    try:
        asyncio.run(main(sys.argv[1], sys.argv[2], sys.argv[3] if len(sys.argv) == 4 else ""))
    except KeyboardInterrupt:
        pass
