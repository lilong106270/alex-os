#!/usr/bin/env python3
"""o132: rt_* size validation for rt_sigaction (13), rt_sigprocmask (14),
rt_sigsuspend (130) -- the lenient trio from o131's sibling audit.
Host-verified (2026-11-04): all three demand sigsetsize == 8
(sizeof kernel sigset_t); 16 -> EINVAL. rt_sigsuspend checks size
BEFORE blocking (pending signal + size 16 -> immediate EINVAL, not
delivery), so the check goes first in that case too.
Untouched (already correct): rt_sigpending (127), rt_sigtimedwait (128).
Impact: glibc and musl wrappers pass 8 for all three (strace-confirmed
for sigaction/sigprocmask; same _NSIG/8 convention elsewhere), and the
guest's own probes/LTP callers pass 8, so tightening breaks no caller."""
import sys

P = "src/process.c"
s = open(P).read()

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"anchor miss ({n} != {count}): {old[:110]!r}"
    s = s.replace(old, new)

rep("""  case 13: {                                  /* rt_sigaction(sig, act, oact, size) */
   int sig = (int)f->rdi;""",
    """  case 13: {                                  /* rt_sigaction(sig, act, oact, size) */
   if(f->r10 != 8){ f->rax = (u64)-22; return; }   /* o132: sigsetsize must be sizeof(sigset_t) */
   int sig = (int)f->rdi;""")

rep("""  case 14: {                                  /* rt_sigprocmask(how, set, oset, size) - per-thread mask (o90) */
   lxthr_t* pmt = lx_cur_thr();""",
    """  case 14: {                                  /* rt_sigprocmask(how, set, oset, size) - per-thread mask (o90) */
   if(f->r10 != 8){ f->rax = (u64)-22; return; }   /* o132: sigsetsize must be sizeof(sigset_t) */
   lxthr_t* pmt = lx_cur_thr();""")

rep("""  case 130: {                                /* rt_sigsuspend(mask, len) — A-7 */
   if(!f->rdi || !lx_range_ok(pr, f->rdi, 8) || lx_buf_denied(pr, f->rdi, 8, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */""",
    """  case 130: {                                /* rt_sigsuspend(mask, len) — A-7 */
   if(f->rsi != 8){ f->rax = (u64)-22; return; }   /* o132: sigsetsize must be sizeof(sigset_t) (2nd arg); checked before blocking (kernel order) */
   if(!f->rdi || !lx_range_ok(pr, f->rdi, 8) || lx_buf_denied(pr, f->rdi, 8, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */""")

open(P, "w").write(s)
print("o132 written")
