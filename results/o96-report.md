# O96: timer/signal fidelity (setitimer, alarm, pause, POSIX timers) — P4 fourth step

Status: **DONE** (2026-11-01). Definitive: o96 15/15 x2 rounds + full
regression chain o95..o81 green (15 entries).

## Delivered

The timer side of the signal model is now faithful: a process can arm
interval timers, sleep on signals, and query what is pending, the way
real programs expect.

- `setitimer`/`getitimer` (ITIMER_REAL/SIGALRM, VIRTUAL/SIGVTALRM,
  PROF/SIGPROF), `alarm` (shares the ITIMER_REAL slot, returns
  ceil(remaining seconds) — pinned on the host), `pause` (returns
  -EINTR on any wakeable signal; SA_RESTART does not restart it),
  POSIX timers (`timer_create`/`settime`/`gettime`/`delete` for
  SIGEV_SIGNAL and SIGEV_NONE; `timer_getoverrun` returns 0),
  `rt_sigpending` (signals raised while blocked).
- Delivery model, unchanged and now load-bearing: timer expiries are
  checked at syscall entry and inside every blocking wait's poll, and
  only set the pending bit; handler invocation still happens at the
  syscall boundary, exactly like kill. Standard-signal coalescing
  falls out of the bitmask (two raises while blocked deliver once).
- Fork children do not inherit interval/POSIX timers (POSIX rule);
  exec preserves them (no change to the exec path).

## Two real bugs found by the probe

1. `nanosleep` slept straight to its deadline without polling the
   EINTR predicate (an o90 shortcut). A timer firing mid-sleep was
   never noticed, so interval expirations coalesced into one pending
   bit and the sleep never EINTRed (probe counted 1 instead of 3).
   Fixed: per-tick polling with remaining-time reporting, same house
   pattern as futex/read waits.
2. `clock_nanosleep` ignored TIMER_ABSTIME and treated absolute
   deadlines as relative durations. CPython's `time.sleep` uses
   absolute `clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, ...)`
   (pinned by host strace), so every EINTR retry restarted a ~26s
   sleep and the probe hung for the full 900s budget. Fixed:
   absolute deadlines honored (MONOTONIC on the tick base shared
   with clock_gettime, REALTIME on the epoch base); relative path
   unchanged. This was a pre-existing bug that the EINTR fix exposed.

## Verification (guest probe105, 15 checks)

Python: TM-GETITIMER, TM-ITIMER (0.3/0.2 interval, exactly 3 fires
over 0.75s), TM-ALARM (alarm(0) cancels the interval), TM-PAUSE,
TM-PEND, TM-COALESCE, TM-FORK. Header-free raw-syscall C program:
TM-PT-CREATE, TM-PT-GETTIME, TM-PT-FIRE, TM-PT-OVERRUN,
TM-PT-DEL (gettime after delete fails).

- r1: 12/15 — ITIMER, COALESCE, PT-FIRE failed (bug 1 above, plus
  a probe bug: the coalescing count was captured after the unblock
  syscall, whose exit boundary had already delivered).
- r2: killed mid-run by a host VM replacement; the rerun died in
  0.5s on the wiped toolchain (missing librustc_driver/OVMF) and the
  recovery script's lost exec bit — both handled by the standing
  discipline (bash-explicit recover, then rerun).
- r2 rerun: 3/15 with a 900s hang — bug 2 above.
- r3: 15/15. Definitive chain via run-chain.sh checkpoints: o96
  15/15, o95 8/8, o94 15/15, o93 16/16, o91 6/6, o90 6/6, o89 6/6,
  o88 6/6, o87 8/8, o86 7/7, o85 6/6, o84 7/7, o83 7/7, o82 8/8,
  o81 4/4. The chain was killed mid-o84 by another host VM
  replacement and resumed from checkpoints (11 skipped, 4 rerun) —
  third live proof of the discipline.

## Boundaries (deliberate, v1)

- ITIMER_VIRTUAL/PROF measure wall ticks, not process CPU time (no
  per-process CPU accounting yet).
- TIMER_ABSTIME for REALTIME uses the epoch base; MONOTONIC-family
  clocks share the tick base.
- SIGEV_THREAD and SIGEV_THREAD_ID not implemented (-EINVAL);
  `timer_getoverrun` returns 0 (matches the blocked-signal
  observation on the host for both standard and realtime signals).
- `sigtimedwait`/`sigwaitinfo` not implemented (deferred to the
  daemon-basics step if a service needs them).
- SA_RESTART + nanosleep restart behavior follows the existing
  house EINTR predicate (documented, pre-existing).
