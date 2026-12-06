#!/usr/bin/env python3
"""One-shot relay between the softphone UI (in a container) and the SIP client on a Pi.

The UI side speaks the client's line protocol (softphone/SPEC.md section 4) over
TCP. A connection starts with a line "<token> client" or "<token> wifi". The
"client" one is accepted ONCE: it runs the SIP client on the Pi through ssh and
passes lines both ways, and this program exits when it ends. A "wifi" one runs
the Wi-Fi helper (softphone/SPEC.md section 7c) on the Pi, one at a time, as
often as the screen wants it. Used by run-pi.sh; see docs/remote-ui.md.

  pi-relay.py --port 7777 --token T --pi 192.168.1.10 --serial-env 'SIP_SERVER=host:5080'

--trace prints the protocol lines to stderr; logins and Wi-Fi passwords
(ACCOUNT, ENROL, DEVICE, CONNECT) are hidden.
"""
import argparse
import asyncio
import hmac
import sys

HIDDEN = (b"ACCOUNT", b"ENROL", b"DEVICE", b"CONNECT")


def trace(on, arrow, line):
    if on:
        word = line.split(b" ", 1)[0].strip()
        text = word.decode(errors="replace") + " ..." if word in HIDDEN else line.decode(errors="replace").rstrip()
        print(f"relay {arrow} {text}", file=sys.stderr, flush=True)


async def pump(reader, write, arrow, on):
    while True:
        line = await reader.readline()
        if not line:
            return
        trace(on, arrow, line)
        write(line)


async def main():
    p = argparse.ArgumentParser()
    p.add_argument("--port", type=int, required=True)
    p.add_argument("--token", required=True)
    p.add_argument("--pi", required=True, help="address of the Pi (ssh as root)")
    p.add_argument("--env", default="", help="environment for the client on the Pi, e.g. 'SIP_SERVER=h:5080 AUDIO_DEVICE=default'")
    p.add_argument("--wait", type=int, default=180, help="seconds to wait for the connection")
    p.add_argument("--trace", action="store_true")
    a = p.parse_args()

    done = asyncio.Event()
    connected = asyncio.Event()
    taken = False
    wifi_busy = False

    async def handle(r, w):
        nonlocal taken, wifi_busy
        try:
            first = await asyncio.wait_for(r.readline(), 5)
        except asyncio.TimeoutError:
            first = b""
        token, _, role = first.strip().partition(b" ")
        role = role.strip().decode(errors="replace")
        ok = hmac.compare_digest(token, a.token.encode())
        if not ok or (role == "client" and taken) or (role == "wifi" and wifi_busy) or role not in ("client", "wifi"):
            print("relay: refused a connection", file=sys.stderr, flush=True)
            w.close()
            return
        if role == "client":
            taken = True
            connected.set()
            remote = f"env {a.env} sip-client -c /usr/share/stun/config/sip-device.lua -a control"
        else:
            wifi_busy = True
            remote = "wifi-helper"
        ssh = await asyncio.create_subprocess_exec(
            "ssh", "-T", "-o", "ConnectTimeout=10",
            "-o", "PreferredAuthentications=none,password,keyboard-interactive",
            "-o", "NumberOfPasswordPrompts=0", f"root@{a.pi}", remote,
            stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE)
        print(f"relay: {role} connected; started on {a.pi}", file=sys.stderr, flush=True)
        up = asyncio.create_task(pump(r, ssh.stdin.write, "->", a.trace))
        down = asyncio.create_task(pump(ssh.stdout, w.write, "<-", a.trace))
        await asyncio.wait({up, down}, return_when=asyncio.FIRST_COMPLETED)
        up.cancel()
        down.cancel()
        try:
            ssh.stdin.close()
            await asyncio.wait_for(ssh.wait(), 8)
        except Exception:
            ssh.kill()
        w.close()
        print(f"relay: {role} finished", file=sys.stderr, flush=True)
        if role == "client":
            done.set()
        else:
            wifi_busy = False

    # All addresses: the container reaches this machine only that way.
    server = await asyncio.start_server(handle, "0.0.0.0", a.port)
    print(f"relay: waiting on port {a.port}", file=sys.stderr, flush=True)
    # The time limit is for the wait for the first connection only; once the
    # phone is connected the session lasts until either side ends.
    try:
        await asyncio.wait_for(connected.wait(), a.wait)
    except asyncio.TimeoutError:
        print("relay: nobody connected; stopping", file=sys.stderr, flush=True)
        server.close()
        return
    await done.wait()
    server.close()


asyncio.run(main())
