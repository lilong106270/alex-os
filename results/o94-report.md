# O94: netlink (NETLINK_ROUTE dump) — P4 second step

Status: **DONE** (2026-10-31). Defnitive: o94 15/15 x2 rounds + full
regression chain o93..o81 green (13 entries).

## Delivered

`socket(AF_NETLINK)` with protocol `NETLINK_ROUTE` (0): guest programs
can now perform the standard rtnetlink dump queries real tools start
with — `ip addr`, `ip link`, `ip route`, pyroute2, systemd-networkd
probes, language stdlib netlink helpers.

- New ep kind `EP_NL = 19`; up to 8 concurrent netlink sockets
  (`nls[8]`, refs-counted like the o93 ux registry: dup/fork/release
  all covered). Port id defaults to the process tid and is overridable
  via `bind()`; `groups` recorded (multicast listen not delivered, v1).
- Requests are answered by synthesizing the guest's real topology:
  - `RTM_GETLINK` (18): lo (idx 1) + eth0 (idx 2) with IFLA_IFNAME,
    MTU (65536 / 1500), ADDRESS (real NIC MAC), BROADCAST, OPERSTATE,
    CARRIER, queue counts, zeroed STATS/STATS64 (v1 simplification).
  - `RTM_GETADDR` (22): 127.0.0.1/8 on lo, 10.0.2.15/24 on eth0 with
    broadcast, label, CACHEINFO (permanent lifetimes), IFA_FLAGS.
  - `RTM_GETROUTE` (26): connected 10.0.2.0/24 + default via
    10.0.2.2, table main (254), protocols kernel/static.
  - Index-filtered single queries work without NLM_F_DUMP; dump
    answers are multipart and end with NLMSG_DONE.
  - Unknown/wrong requests get a proper NLMSG_ERROR (-EOPNOTSUPP,
    echoing the original header). IPv6 is absent, honestly: the guest
    has no v6 stack, so no v6 entries are fabricated.
- Socket surface: socket type RAW/DGRAM enforced, protocol must be
  NETLINK_ROUTE (-EPROTONOSUPPORT otherwise); bind/connect/
  getsockname/getpeername with sockaddr_nl; sendto/sendmsg/write
  feed the request engine; recvfrom/recvmsg/read drain the answer
  queue with MSG_PEEK and MSG_TRUNC length semantics (pyroute2's
  sizing call), blocking reads poll, empty non-blocking reads return
  -EAGAIN. FIONREAD reports pending bytes; stat reports S_IFSOCK.
- Ground truth was pinned on the host first (strace + python):
  message layouts, attribute ids from the host's linux/*.h headers,
  and the classic trap — RTM_GETLINK is 18 while the *reply* type is
  RTM_NEWLINK 16.

## Verification (guest python probe103, 15 checks)

NL-SOCK / BIND / GETSOCKNAME / LINK (both ifaces, names + MTU) /
SEQ (request seq echoed) / ADDR (both v4 addrs) / SENDMSG path /
PEEK (peek then full read, byte-identical) / ROUTE (gateway +
connected /24) / GETONE (index-filtered, no DUMP flag) / ERROR
(NLMSG_ERROR -95 for a NEWLINK request) / EAGAIN.

- r1: 14/15 — GETONE failed: the index-filter length gate was 36
  but a bare request is 32 bytes, so the filter never engaged and a
  single query degenerated into a full dump. Gate corrected to 24.
- r2 (fixed tree): 15/15. Definitive round 2 + regression chain run
  through `run-chain.sh` with on-disk checkpoints: o94 15/15,
  o93 16/16, o91 6/6, o90 6/6, o89 6/6, o88 6/6, o87 8/8, o86 7/7,
  o85 6/6, o84 7/7, o83 7/7, o82 8/8, o81 4/4.
- The chain itself was killed mid-o90 by a host VM replacement; the
  checkpoint resume skipped the three banked passes and finished the
  rest green — first live proof of the checkpoint-resume discipline.

## Boundaries (deliberate, v1)

- Read-only: NEWLINK/NEWADDR/NEWROUTE writes, address/link mutation,
  and rule/table management are not implemented (error reply).
- No multicast notifications (no link/address change events), no
  NETLINK_GENERIC, no SOCK_DIAG, no uevent (NETLINK_KOBJECT_UEVENT),
  no other families. Link statistics are zero-filled.
- Answer queue is a fixed 4 KiB snapshot per socket; a request batch
  is answered from the first message stream only.
