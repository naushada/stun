# SIP call flow, as logged

One session of the softphone (run in a container on a Mac, `SIP_LOG_LEVEL=debug`)
against the Kamailio server, 2026-12-05 07:19:03 to 08:01:28 UTC. It shows
registration, the server's keep-alive pings, two calls that timed out and one
that connected without audio.

| Name here | What it is |
| --- | --- |
| `DEVICE` | the softphone, user `00000000000000aa`, address `10.88.3.229:5090` inside its container |
| `NAT` | the home router; `CLIENT_IP` is its public address |
| `SERVER` | Kamailio 6.1.6 at `SERVER_IP:5080`, UDP |
| `PEER` | `bob`, a second SIP client behind the same router |

Public addresses are replaced by `CLIENT_IP` and `SERVER_IP`. Digest nonces are
left out, and the client already writes `response="***"`. The router is not drawn:
it rewrites `10.88.3.229:5090` to `CLIENT_IP:<port>`, which the server reports
back as `received=` and `rport=`.

## 1. Registration

```mermaid
sequenceDiagram
    participant D as DEVICE
    participant S as SERVER
    Note over D,S: 07:19:03, Call-ID fd6aa17c, From tag 7jjHSavKFmSjr
    D->>S: REGISTER sip:SERVER_IP:5080, CSeq 1001360986, Expires 300
    S-->>D: 401 Unauthorized, WWW-Authenticate Digest realm SERVER_IP, MD5
    D->>S: REGISTER with Authorization, CSeq 1001360987
    S-->>D: 200 OK, Contact expires=300, received=CLIENT_IP port 31976
    Note over S: stores the private Contact and the public address it came from
    loop about every 25 s
        S->>D: OPTIONS from sip:pinger@SERVER_IP, CSeq 1
        D-->>S: 200 OK
    end
    loop every 2 to 3.5 min
        D->>S: REGISTER with the previous nonce
        alt nonce still accepted
            S-->>D: 200 OK
        else server wants a new one
            S-->>D: 401 Unauthorized with a new nonce
            D->>S: REGISTER, CSeq one higher
            S-->>D: 200 OK
        end
    end
```

## 2. A call nobody answered (twice)

The first at 07:23:36 (Call-ID `a0a38572`), the second at 07:29:53 (`8106ea5d`).

```mermaid
sequenceDiagram
    participant D as DEVICE
    participant T as STUN server
    participant S as SERVER
    participant P as PEER
    D->>T: Binding request (before the INVITE)
    T-->>D: mapped address CLIENT_IP port 32040
    D->>S: INVITE sip:bob, CSeq 1001360987, SDP audio CLIENT_IP 32040 PCMU
    S-->>D: 407 Proxy Authentication Required
    D->>S: ACK
    D->>S: INVITE with Proxy-Authorization, CSeq 1001360988
    Note over D,S: 5 s without a reply
    S-->>D: 07:23:41, 100 trying
    S->>P: INVITE (not in this log)
    Note over P: no reply, not even 180 Ringing
    S-->>D: 07:24:07, 408 Request Timeout
    D->>S: ACK
```

| | Call 1 | Call 2 |
| --- | --- | --- |
| INVITE | 07:23:36 | 07:29:53 |
| STUN mapped port | 32040 | 31687 |
| `100 trying` | 07:23:41 | 07:29:57 |
| `408 Request Timeout` | 07:24:07 | 07:30:23 |

**Reading:** the account was still registered, but nothing answered for it. In
that debugging session `bob` was found to have stopped while its registration
remained, the likely reason. A registration does not prove the peer is running.

## 3. A call that connected, without audio

07:34:48, Call-ID `3126e029`, From tag `g5y91Ze4r1aHK`.

```mermaid
sequenceDiagram
    participant D as DEVICE
    participant T as STUN server
    participant S as SERVER
    participant P as PEER
    D->>T: Binding request
    T-->>D: mapped address CLIENT_IP port 33049
    D->>S: INVITE sip:bob, CSeq 1001360989, SDP audio CLIENT_IP 33049 PCMU
    S-->>D: 407 Proxy Authentication Required
    D->>S: ACK
    D->>S: INVITE with Proxy-Authorization, CSeq 1001360990
    S-->>D: 100 trying
    S->>P: INVITE (not in this log)
    P-->>S: 200 OK (not in this log)
    S-->>D: 07:34:49, 200 OK, To tag NmejyKK4pt55S
    Note over D,S: Record-Route SERVER_IP 5080, Contact CLIENT_IP 32333, SDP audio CLIENT_IP 33048 PCMU
    D->>S: ACK to the peer Contact, Route through SERVER
    S->>P: ACK (not in this log)
    Note over D,P: media negotiated, both SDPs name the same public address CLIENT_IP
    D--xP: RTP to CLIENT_IP 33048, 3762 packets sent
    P--xD: nothing received
    Note over D: 07:36:04, media stopped after 75269 ms
    D->>S: BYE, CSeq 1001360991
    S->>P: BYE (not in this log)
    P-->>S: 200 OK (not in this log)
    S-->>D: 200 OK
```

Media statistics at the end:

```
sent=3762 received=0 duration_ms=75269 max_tick_gap_ms=25 late_ticks=0
capture_dry=0 played=0 jb_lost=0 jb_late=0 jb_underruns=0 jb_overflows=0
```

**Reading:** signalling worked and audio did not. Both ends were behind one
router, and each was told to send to that router's own public address, which
needs "hairpin" NAT. The sender ran normally (3762 packets of 20 ms, no late
ticks), yet nothing arrived. The fix was to relay audio through the server: see
[Phase C of the server setup](kamailio-contabo-setup.md). With the relay, the SDP
each side receives names `SERVER_IP` instead.

## 4. Every registration

All use Call-ID `fd6aa17c`. "401 first" means the server asked for a new nonce
before accepting.

| Time | CSeq (last) | 401 first | Public port seen |
| --- | --- | --- | --- |
| 07:19:03 | 1001360987 | yes | 31976 |
| 07:21:05 | 1001360988 | no | 31976 |
| 07:23:32 | 1001360989 | no | 31976 |
| 07:26:40 | 1001360991 | yes | 31976 |
| 07:28:43 | 1001360992 | no | 31976 |
| 07:32:14 | 1001360994 | yes | 31976 |
| 07:35:27 | 1001360995 | no | 31976 |
| 07:37:47 | 1001360997 | yes | 31976 |
| 07:40:33 | 1001360998 | no | 31976 |
| 07:43:07 | 1001361000 | yes | **32886** |
| 07:46:31 | 1001361002 | yes | **32560** |
| 07:48:24 | 1001361004 | yes | **31812** |
| 07:51:15 | 1001361006 | yes | **31619** |
| 07:53:15 | 1001361008 | yes | **31618** |
| 07:55:06 | 1001361010 | yes | **32495** |
| 07:57:30 | 1001361012 | yes | **32561** |
| 08:00:46 | 1001361013 | no | 32561 |

## 5. Keep-alive pings and their gaps

`OPTIONS` arrived and was answered every 25 s from 07:19:05 to 07:42:03, except
for the gaps below.

| No ping between | Length |
| --- | --- |
| 07:42:03 and 07:43:22 | 79 s |
| 07:44:11 and 07:53:15 | 9 min 4 s |
| 07:53:15 and 07:55:22 | 2 min 7 s |
| 07:56:12 and 07:57:43 | 91 s |

Pings were regular again from 07:57:43 to the end of the log, 08:01:28.

**Open question:** from 07:43 the router kept giving the device a new public port,
and pings went missing. Until the next `REGISTER` the server holds the old port,
so a call to the device in such a gap would probably not reach it. The log does
not show why the port changed (a sleeping Mac and the router are both possible).
Watch for this on the Raspberry Pi.

## 6. The messages in full

`INVITE` with credentials (call 3). Sofia's dump omits the 122-byte SDP body,
which the client logs separately.

```
INVITE sip:bob@SERVER_IP:5080 SIP/2.0
v: SIP/2.0/UDP 10.88.3.229:5090;rport;branch=z9hG4bKNNNt5S289XFaQ
Max-Forwards: 70
f: sip:00000000000000aa@SERVER_IP;tag=g5y91Ze4r1aHK
t: sip:bob@SERVER_IP:5080
i: 3126e029-6b21-1240-7fbd-da5a9f93229c
CSeq: 1001360990 INVITE
m: <sip:10.88.3.229:5090;transport=udp>
User-Agent: sofia-sip/1.12.11devel
Allow: INVITE,ACK,BYE,CANCEL,OPTIONS,PRACK,MESSAGE,SUBSCRIBE,NOTIFY,REFER,UPDATE
k: timer,100rel
Proxy-Authorization: Digest username="00000000000000aa",realm="SERVER_IP",nonce="...",algorithm=MD5,uri="sip:bob@SERVER_IP:5080",response="***"
c: application/sdp
l: 122
```

The SDP offered:

```
v=0
o=- 0 0 IN IP4 CLIENT_IP
s=-
c=IN IP4 CLIENT_IP
t=0 0
m=audio 33049 RTP/AVP 0
a=rtpmap:0 PCMU/8000
```

The answer:

```
SIP/2.0 200 OK
v: SIP/2.0/UDP 10.88.3.229:5090;received=CLIENT_IP;rport=31976;branch=z9hG4bKNNNt5S289XFaQ
Record-Route: <sip:SERVER_IP:5080;lr=on;ftag=g5y91Ze4r1aHK>
f: sip:00000000000000aa@SERVER_IP;tag=g5y91Ze4r1aHK
t: sip:bob@SERVER_IP:5080;tag=NmejyKK4pt55S
i: 3126e029-6b21-1240-7fbd-da5a9f93229c
CSeq: 1001360990 INVITE
m: <sip:CLIENT_IP:32333;transport=udp>
User-Agent: sofia-sip/1.12.11devel
c: application/sdp
l: 122

v=0
o=- 0 0 IN IP4 CLIENT_IP
s=-
c=IN IP4 CLIENT_IP
t=0 0
m=audio 33048 RTP/AVP 0
a=rtpmap:0 PCMU/8000
```

A keep-alive ping and its reply:

```
OPTIONS sip:10.88.3.229:5090;transport=udp SIP/2.0
Via: SIP/2.0/UDP SERVER_IP:5080;branch=z9hG4bK8783178
From: sip:pinger@SERVER_IP;tag=uloc-...
To: sip:10.88.3.229:5090;transport=udp
CSeq: 1 OPTIONS

SIP/2.0 200 OK
Accept: application/sdp
Allow: INVITE,ACK,BYE,CANCEL,OPTIONS,PRACK,MESSAGE,SUBSCRIBE,NOTIFY,REFER,UPDATE
```
