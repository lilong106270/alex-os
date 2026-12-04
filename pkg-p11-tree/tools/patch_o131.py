#!/usr/bin/env python3
"""o131: signalfd (282) vs signalfd4 (289) argument split.
The guest treated both as if rdx were sizemask (demanding rdx==8).
Host-verified Linux semantics (2026-11-04):
- signalfd4 (289): rdx IS sizemask and must equal sizeof(sigset_t)=8
  (host: 4/16/128 -> EINVAL, 8 -> fd). Unchanged.
- signalfd (282): there is NO sizemask; rdx is FLAGS. The old check
  made signalfd(fd, mask, 0) fail with EINVAL on the guest while real
  Linux succeeds, and made flags=8 (not a valid flag) succeed.
  Kernel do_signalfd allows only SFD_CLOEXEC|SFD_NONBLOCK.
  (Host raw 282 returns blanket EINVAL under this sandbox's filter,
  like its other documented deviations, so 282's semantics are taken
  from kernel source + the glibc/musl wrappers, both of which call
  289 with size 8 -- confirmed by strace.)
Siblings audited, not changed (lenient direction, libc callers pass 8):
rt_sigaction (13), rt_sigprocmask (14), rt_sigsuspend (130) do not
validate their size argument at all; rt_sigpending (127) and
rt_sigtimedwait (128) correctly demand 8."""
import sys

P = "src/process.c"
s = open(P).read()

old = """  case 282: case 289: {                      /* signalfd / signalfd4 — P1 basic */
   if(f->rdx != 8){ f->rax = (u64)-22; return; }
"""
new = """  case 282: case 289: {                      /* signalfd / signalfd4 — P1 basic; o131: 282's rdx is FLAGS, 289's rdx is sizemask */
   u64 sfd_flags;
   if(f->rax == 289){
    if(f->rdx != 8){ f->rax = (u64)-22; return; }   /* signalfd4 sizemask must be sizeof(sigset_t) */
    sfd_flags = f->r10;
   } else {
    sfd_flags = f->rdx;                             /* signalfd has no sizemask; rdx is flags */
   }
   if(sfd_flags & ~(0x80000u | 0x800u)){ f->rax = (u64)-22; return; }   /* kernel do_signalfd: only SFD_CLOEXEC|SFD_NONBLOCK */
"""
assert s.count(old) == 1, "282 anchor miss"
s = s.replace(old, new)

old2 = """   if(f->rax == 289){                        /* signalfd4 flags live in r10 */
    if(f->r10 & 0x800) pr->ep[ufd].nb = 1;   /* SFD_NONBLOCK */
    if(f->r10 & 0x80000) pr->ep[ufd].cx = 1; /* SFD_CLOEXEC */
   }
"""
new2 = """   if(sfd_flags & 0x800) pr->ep[ufd].nb = 1;   /* SFD_NONBLOCK */
   if(sfd_flags & 0x80000) pr->ep[ufd].cx = 1; /* SFD_CLOEXEC */
"""
assert s.count(old2) == 1, "282 flags anchor miss"
s = s.replace(old2, new2)

open(P, "w").write(s)
print("o131 written")
