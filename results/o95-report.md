# O95: syslog (/dev/log) — P4 third step

Status: **DONE** (2026-10-31). Definitive: o95 8/8 x2 rounds + full
regression chain o94..o81 green (14 entries).

## Delivered

Guest programs can now log the normal way: `syslog()` calls land in
`/var/log/syslog` on the ext2 data volume, persistently, one line per
message, payload as sent.

- Kernel syslog sink for `/dev/log`: when a datagram targets
  `/dev/log` and no userspace socket is bound there, the kernel
  appends it to `/var/log/syslog` (creating `/var/log` and the
  `/dev/log` socket node on first use, so `stat /dev/log` shows a
  socket) and echoes `[SYSLOG]` to serial. A bound receiver always
  wins; a future syslogd takes over by unlinking the node and binding
  its own socket — the normal stale-socket dance, nothing special.
- Coverage: connected send/sendto/write after `connect()`, addressed
  `sendto()`, and `sendmsg()` (addressed and connected) — the paths
  glibc and CPython actually use. glibc's own framing (timestamp,
  `ident[pid]`, `<pri>`) passes through untouched; the sink does not
  reformat, filter by facility, or rotate.
- Host ground truth pinned first with strace: glibc opens an
  AF_UNIX SOCK_DGRAM socket, connects to `/dev/log` (at `openlog()`
  with LOG_NDELAY, lazily otherwise), and `sendto()`s
  `<pri>Mon DD HH:MM:SS ident[pid]: msg`. Priority = facility*8 +
  severity (DAEMON+INFO=30, AUTHPRIV+ERR=83, USER+INFO=14).

## Verification (guest probe104, 8 checks)

SL-PY (Python syslog module, ident o95py), SL-PRI (`<83>` prefix for
AUTHPRIV|ERR), SL-RAW (raw connected datagram), SL-C (glibc C
program via guest gcc, `o95c[pid]`), SL-NODE (`test -S /dev/log`).

- r1: 7/8 — SL-C failed at guest compile: `syslog.h: No such file
  or directory`. Real gap, not a probe artifact: the image's header
  set only covered the hello.c stdio chain (o89 pattern). Fixed in
  the image maker by adding the syslog.h closure (top-level stub +
  sys/syslog.h + bits/syslog-path.h); no kernel change.
- r2: 8/8. Definitive chain via run-chain.sh checkpoints: o95 8/8,
  o94 15/15, o93 16/16, o91 6/6, o90 6/6, o89 6/6, o88 6/6, o87 8/8,
  o86 7/7, o85 6/6, o84 7/7, o83 7/7, o82 8/8, o81 4/4.
- The chain was killed mid-o91 by a host VM replacement and resumed
  from its on-disk checkpoints (o95/o94/o93 skipped, o91..o81 rerun
  green) — second live proof of the checkpoint-resume discipline.

## Boundaries (deliberate, v1)

- No facility/severity filtering, no log rotation, no rate limiting,
  no remote syslog, no `/dev/log` forwarding to a daemon protocol.
- Message cap 4096 bytes (longer payloads truncated in the file, full
  length still returned to the sender).
- `getpeername()` on a sink-connected socket returns -107 (ENOTCONN
  class deviation, minor: nothing in glibc/CPython syslog paths calls
  it). A userspace syslogd replacing the sink is a later step.
- `/dev` itself is created on first syslog use when missing; the
  guest has no devtmpfs, so this is just an ext2 directory.
