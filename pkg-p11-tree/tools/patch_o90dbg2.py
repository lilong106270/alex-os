#!/usr/bin/env python3
"""TEMPORARY o90 debug stage 2: log sigaltstack(131) args and checks.
Go 1.22's raw sigaltstack wrapper (0x478100) suicides to 0xF1 on ANY
error return; stage-1 DBG showed no mmap/mprotect/munmap ENOMEM, so
the failing call is sigaltstack itself (or another error-returning
syscall). Log ss/oss + range_ok/denied before deciding. Revert after定罪."""
import sys
P = "src/process.c"
s = open(P).read()

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"anchor miss ({n} != {count}): {old[:110]!r}"
    s = s.replace(old, new)

rep("""  case 131: {                                  /* sigaltstack(ss=rdi, oss=rsi) - per-thread (o96) */
   lxthr_t* alt = lx_cur_thr();
   if(!alt){ f->rax = (u64)-38; return; }
   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, 24) || lx_buf_denied(pr, f->rsi, 24, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */""",
"""  case 131: {                                  /* sigaltstack(ss=rdi, oss=rsi) - per-thread (o96) */
   lxthr_t* alt = lx_cur_thr();
   if(!alt){ f->rax = (u64)-38; return; }
   { serial_text("[DBG-ALT] ss="); serial_hex64(f->rdi); serial_text(" oss="); serial_hex64(f->rsi); serial_text(" rng="); serial_hex32((u32)((f->rdi ? lx_range_ok(pr, f->rdi, 24) : 2) | (f->rsi ? (lx_range_ok(pr, f->rsi, 24) ? 4 : 0) : 0))); serial_text(" den="); serial_hex32((u32)((f->rdi ? lx_buf_denied(pr, f->rdi, 24, false) : 2) | (f->rsi ? (lx_buf_denied(pr, f->rsi, 24, true) ? 4 : 0) : 0))); serial_text("\\r\\n"); }
   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, 24) || lx_buf_denied(pr, f->rsi, 24, true)){ serial_text("[DBG-ALT-FAIL] oss\\r\\n"); f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */""")

rep("""   if(f->rdi){ if(!lx_range_ok(pr, f->rdi, 24) || lx_buf_denied(pr, f->rdi, 24, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */""",
"""   if(f->rdi){ if(!lx_range_ok(pr, f->rdi, 24) || lx_buf_denied(pr, f->rdi, 24, false)){ serial_text("[DBG-ALT-FAIL] ss\\r\\n"); f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */""")

open(P, "w").write(s)
print("o90dbg2 written")
