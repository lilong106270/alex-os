# O97: daemon basics (double-fork, setsid, pidfile, signals) — P4 fifth step

Status: **DONE** (2026-11-01). Definitive: o97 12/12 x2 rounds + full
regression chain o96..o81 green (16 entries).

## Delivered

A real program can now daemonize on Alex OS the standard way and
stay alive as a detached service: double-fork, setsid into a new
session, chdir to /, umask 0, redirect 0/1/2 to /dev/null, write a
pidfile, refuse a second instance while the first lives, ignore
SIGHUP, and exit cleanly on SIGTERM.

## What was already there, and the one real bug

Recon first: the whole session/group surface already existed
(setsid with the already-a-group-leader EPERM rule, setpgid,
getpgid/getsid/getpgrp, umask, chdir, synthetic /dev/null, orphan
reparenting to pid 1 — the guest's getppid reports 1 for orphans,
exactly like the host). So this step's kernel work was one real
gap, found by the probe:

- File creation honored neither the open mode argument nor umask.
  open/openat never read their mode argument (openat's mode lives
  in r10), the umask was stored by the umask syscall but never
  applied, and the VFS create path never received a mode at all
  (ext2_create_file hardcodes 0644). Fixed at both layers: the
  dispatch now takes the mode (open: rdx, openat: r10, openat2:
  how.mode) and masks it with the process umask, and vfs_open
  applies the resulting mode to a freshly created ext2 file.
  Native callers pass 0644 with the default 022 umask, so their
  results are unchanged; FAT volumes still store no unix perms
  and ramfs keeps 0755.

## Verification (guest probe106, 12 checks)

A Python controller forks the daemon inline and checks, against
the daemon's own status file and heartbeat: DM-SESSION (sid ==
pgid, the setsid leader's id), DM-PPID (reparented to 1),
DM-CWD (/), DM-UMASK (a file created under umask 0 lands 0666),
DM-HB (heartbeat keeps growing after the parent exits),
DM-SINGLETON (a second instance finds the live pidfile owner
and exits), DM-HUP (heartbeat continues past SIGHUP),
DM-TERM (heartbeat stops and a TERM marker is written),
DM-NOLEAK (a write to the redirected stdout never reaches the
serial log), plus MOUNTED, PROBE_DONE, NO_TRIPLE.

- r1: 8/12. Two probe bugs, not kernel bugs: the ppid
  expectation (guessed orphan ppid 0; disk forensics showed 1),
  and two races (waitpid reaps the intermediate child, not the
  marker-writing grandchild; and kill(pid, 0) succeeds on a
  zombie — Linux semantics too — so "dead" is observed as
  heartbeat stopped + TERM marker, not via kill-0). The umask
  failure was the real bug above.
- r2: 12/12. Definitive chain via run-chain.sh checkpoints: o97
  12/12, o96 15/15, o95 8/8, o94 15/15, o93 16/16, o91 6/6, o90
  6/6, o89 6/6, o88 6/6, o87 8/8, o86 7/7, o85 6/6, o84 7/7,
  o83 7/7, o82 8/8, o81 4/4. The chain was killed mid-o88 by
  another host VM replacement and resumed from checkpoints
  (8 skipped, 8 rerun) — fourth live proof of the discipline.

## Boundaries (deliberate, v1)

- Singleton via pidfile + kill-0 liveness, not flock: flock is
  accept-only in the guest (o90 boundary), so it cannot exclude.
- Orphan zombies are reaped by the shell's detached reaper on
  its polls, not instantly; kill-0 on a zombie succeeds.
- mkdir still ignores its mode argument (separate pre-existing
  gap, noted for a later step, not changed here).
- No controlling-terminal model: setsid detaches the session
  and group, but there is no ctty HUP-on-close to survive;
  SIGHUP handling is verified by explicit kill, as a service
  would install it.
