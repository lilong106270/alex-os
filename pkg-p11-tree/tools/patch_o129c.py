#!/usr/bin/env python3
"""o129 stage 2b: condition-skip sites must RETURN EFAULT, not silently succeed,
when a present pointer is PROT_NONE (Linux returns EFAULT for a bad user pointer)."""
import sys

P = "src/process.c"
s = open(P).read()

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"anchor miss ({n} != {count}): {old[:110]!r}"
    s = s.replace(old, new)

D = "/* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */"

# case 55 getsockopt: optlen present-but-denied -> EFAULT; optval present-but-denied -> EFAULT
rep("   if(f->r8 && lx_range_ok(pr, f->r8, 4) && !lx_buf_denied(pr, f->r8, 4, false) && !lx_buf_denied(pr, f->r8, 4, true)){   " + D + "\n    u32* optlen = (u32*)(uptr)f->r8;\n    if(*optlen >= 4 && f->r10 && lx_range_ok(pr, f->r10, 4) && !lx_buf_denied(pr, f->r10, 4, true)){ *(u32*)(uptr)f->r10 = 0; *optlen = 4; }   " + D + "\n   }",
    "   if(f->r8 && (!lx_range_ok(pr, f->r8, 4) || lx_buf_denied(pr, f->r8, 4, false) || lx_buf_denied(pr, f->r8, 4, true))){ f->rax = (u64)-14; return; }   " + D + "\n   if(f->r8 && lx_range_ok(pr, f->r8, 4)){\n    u32* optlen = (u32*)(uptr)f->r8;\n    if(*optlen >= 4 && f->r10 && (!lx_range_ok(pr, f->r10, 4) || lx_buf_denied(pr, f->r10, 4, true))){ f->rax = (u64)-14; return; }   " + D + "\n    if(*optlen >= 4 && f->r10 && lx_range_ok(pr, f->r10, 4)){ *(u32*)(uptr)f->r10 = 0; *optlen = 4; }\n   }")

# case 125 capget: data present-but-denied -> EFAULT
rep("   if(f->rsi && lx_range_ok(pr, f->rsi, 24) && !lx_buf_denied(pr, f->rsi, 24, true)){ u8* d = (u8*)(uptr)f->rsi; for(int i = 0; i < 24; i++) d[i] = 0; }   " + D,
    "   if(f->rsi && (!lx_range_ok(pr, f->rsi, 24) || lx_buf_denied(pr, f->rsi, 24, true))){ f->rax = (u64)-14; return; }   " + D + "\n   if(f->rsi && lx_range_ok(pr, f->rsi, 24)){ u8* d = (u8*)(uptr)f->rsi; for(int i = 0; i < 24; i++) d[i] = 0; }")

# case 61 wait4: status / rusage present-but-denied -> EFAULT (after the reap, before the writes)
rep("   if(f->rsi && lx_range_ok(pr, f->rsi, 4) && !lx_buf_denied(pr, f->rsi, 4, true)) *(u32*)(uptr)f->rsi = (u32)wst;   " + D,
    "   if(f->rsi && (!lx_range_ok(pr, f->rsi, 4) || lx_buf_denied(pr, f->rsi, 4, true))){ f->rax = (u64)-14; return; }   " + D + "\n   if(f->rsi && lx_range_ok(pr, f->rsi, 4)) *(u32*)(uptr)f->rsi = (u32)wst;")
rep("   if(f->r10 && lx_range_ok(pr, f->r10, 144) && !lx_buf_denied(pr, f->r10, 144, true)){ u8* rb = (u8*)(uptr)f->r10; for(int i = 0; i < 144; i++) rb[i] = 0; }   " + D,
    "   if(f->r10 && (!lx_range_ok(pr, f->r10, 144) || lx_buf_denied(pr, f->r10, 144, true))){ f->rax = (u64)-14; return; }   " + D + "\n   if(f->r10 && lx_range_ok(pr, f->r10, 144)){ u8* rb = (u8*)(uptr)f->r10; for(int i = 0; i < 144; i++) rb[i] = 0; }")

# case 98 getrusage: rusage present-but-denied -> EFAULT
rep("   if(f->rsi && lx_range_ok(pr, f->rsi, 144) && !lx_buf_denied(pr, f->rsi, 144, true)){ u8* rb = (u8*)(uptr)f->rsi; for(int i = 0; i < 144; i++) rb[i] = 0; }   " + D,
    "   if(f->rsi && (!lx_range_ok(pr, f->rsi, 144) || lx_buf_denied(pr, f->rsi, 144, true))){ f->rax = (u64)-14; return; }   " + D + "\n   if(f->rsi && lx_range_ok(pr, f->rsi, 144)){ u8* rb = (u8*)(uptr)f->rsi; for(int i = 0; i < 144; i++) rb[i] = 0; }")

open(P, "w").write(s)
print("stage 2b written")
