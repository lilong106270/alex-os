#!/usr/bin/env python3
"""o129 stage 2c: futex timeouts + sleep remaining-time writes must RETURN EFAULT
on a present-but-PROT_NONE pointer. As written they silently skip the read/write:
futex then waits forever (probe164 hung the full 600s budget), sleeps return
-EINTR where Linux returns -EFAULT."""
import sys

P = "src/process.c"
s = open(P).read()

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"anchor miss ({n} != {count}): {old[:110]!r}"
    s = s.replace(old, new)

D = "/* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */"

# futex WAIT + WAIT_BITSET timeouts (identical lines, both sites)
rep("    if(f->r10 && lx_range_ok(pr, f->r10, 16) && !lx_buf_denied(pr, f->r10, 16, false)){",
    "    if(f->r10 && (!lx_range_ok(pr, f->r10, 16) || lx_buf_denied(pr, f->r10, 16, false))){ f->rax = (u64)-14; return; }   " + D + " /* o129: a bad timeout pointer is EFAULT at entry (Linux get_timespec64), not an infinite wait */\n    if(f->r10 && lx_range_ok(pr, f->r10, 16) && !lx_buf_denied(pr, f->r10, 16, false)){",
    count=2)

# nanosleep rem (rsi), interrupted path only
rep("     if(f->rsi && lx_range_ok(pr, f->rsi, 16) && !lx_buf_denied(pr, f->rsi, 16, true)){",
    "     if(f->rsi && (!lx_range_ok(pr, f->rsi, 16) || lx_buf_denied(pr, f->rsi, 16, true))){ f->rax = (u64)-14; return; }   " + D + "\n     if(f->rsi && lx_range_ok(pr, f->rsi, 16) && !lx_buf_denied(pr, f->rsi, 16, true)){")

# clock_nanosleep rem (r10), interrupted path only
rep("     if(f->r10 && lx_range_ok(pr, f->r10, 16) && !lx_buf_denied(pr, f->r10, 16, true)){",
    "     if(f->r10 && (!lx_range_ok(pr, f->r10, 16) || lx_buf_denied(pr, f->r10, 16, true))){ f->rax = (u64)-14; return; }   " + D + "\n     if(f->r10 && lx_range_ok(pr, f->r10, 16) && !lx_buf_denied(pr, f->r10, 16, true)){")

open(P, "w").write(s)
print("stage 2c written")
