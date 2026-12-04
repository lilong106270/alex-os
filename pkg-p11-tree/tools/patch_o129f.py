#!/usr/bin/env python3
"""o129 stage 2e: the run-3 killer + four more bare-range-check holes found by
re-scanning every range-only line for a following direct deref:
- fstat fd form: the 144-byte statbuf write had no denied check (probe164 died
  here in run 3: arena fault kills the process, ush errors never reach serial,
  so the run looked like a hang);
- getcwd: direct n+1-byte write; rt_sigsuspend: direct 8-byte mask read;
- statfs/fstatfs: lx_fill_statfs writes 120 bytes directly;
- fcntl SETOWN_EX/GETOWN_EX: direct 8-byte arg read/write;
- getrandom: rng_bytes writes len bytes directly."""
import sys

P = "src/process.c"
s = open(P).read()

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"anchor miss ({n} != {count}): {old[:110]!r}"
    s = s.replace(old, new)

D = "/* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */"

# fstat fd form (the run-3 killer)
rep("   if(!lx_range_ok(pr, bufva, 144)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, bufva, 144) || lx_buf_denied(pr, bufva, 144, true)){ f->rax = (u64)-14; return; }   " + D)

# getcwd
rep("   if(!lx_range_ok(pr, f->rdi, n + 1)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, f->rdi, n + 1) || lx_buf_denied(pr, f->rdi, n + 1, true)){ f->rax = (u64)-14; return; }   " + D)

# rt_sigsuspend
rep("   if(!f->rdi || !lx_range_ok(pr, f->rdi, 8)){ f->rax = (u64)-14; return; }",
    "   if(!f->rdi || !lx_range_ok(pr, f->rdi, 8) || lx_buf_denied(pr, f->rdi, 8, false)){ f->rax = (u64)-14; return; }   " + D)

# statfs / fstatfs
rep("   if(!lx_range_ok(pr, bufva, 120)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, bufva, 120) || lx_buf_denied(pr, bufva, 120, true)){ f->rax = (u64)-14; return; }   " + D)

# fcntl SETOWN_EX (read) / GETOWN_EX (write)
rep("   if(f->rsi == 15){ if(!lx_range_ok(pr, f->rdx, 8)){ f->rax = (u64)-14; return; }",
    "   if(f->rsi == 15){ if(!lx_range_ok(pr, f->rdx, 8) || lx_buf_denied(pr, f->rdx, 8, false)){ f->rax = (u64)-14; return; }   " + D)
rep("   if(f->rsi == 16){ if(!lx_range_ok(pr, f->rdx, 8)){ f->rax = (u64)-14; return; }",
    "   if(f->rsi == 16){ if(!lx_range_ok(pr, f->rdx, 8) || lx_buf_denied(pr, f->rdx, 8, true)){ f->rax = (u64)-14; return; }   " + D)

# getrandom
rep("   if(!lx_range_ok(pr, f->rdi, f->rsi)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, f->rdi, f->rsi) || lx_buf_denied(pr, f->rdi, f->rsi, true)){ f->rax = (u64)-14; return; }   " + D)

open(P, "w").write(s)
print("stage 2e written")
