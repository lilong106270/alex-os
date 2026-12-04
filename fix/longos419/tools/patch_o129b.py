#!/usr/bin/env python3
"""o129 stage 2: second-wave sites (local-mediated derefs) + stage-1 order fixes."""
import sys

P = "src/process.c"
s = open(P).read()

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"anchor miss ({n} != {count}): {old[:110]!r}"
    s = s.replace(old, new)

D = "/* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */"

# ---- stage-1 order fix: TIOCGPTN / TIOCSPTLCK must check BEFORE the deref ----
rep("     *(u32*)(uptr)f->rdx = (u32)e->vfd;\n     if(lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + " f->rax = 0; return;",
    "     if(lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n     *(u32*)(uptr)f->rdx = (u32)e->vfd; f->rax = 0; return;")
rep("     P->unlocked = (*(int*)(uptr)f->rdx == 0);\n     if(lx_buf_denied(pr, f->rdx, 4, false)){ f->rax = (u64)-14; return; }   " + D + " f->rax = 0; return;",
    "     if(lx_buf_denied(pr, f->rdx, 4, false)){ f->rax = (u64)-14; return; }   " + D + "\n     P->unlocked = (*(int*)(uptr)f->rdx == 0); f->rax = 0; return;")

# ---- stage-1 order fix: case 42 guard must sit AFTER the no-read early returns ----
rep("   if(f->rsi && f->rdx && lx_buf_denied(pr, f->rsi, f->rdx, false)){ f->rax = (u64)-14; return; }   " + D + "\n   if(pr->ep[fd].kind == EP_UNIX){ f->rax = (u64)-106; return; }   /* already connected */\n   if(pr->ep[fd].kind == EP_NL){ f->rax = 0; return; }   /* o94: the peer is the kernel */",
    "   if(pr->ep[fd].kind == EP_UNIX){ f->rax = (u64)-106; return; }   /* already connected */\n   if(pr->ep[fd].kind == EP_NL){ f->rax = 0; return; }   /* o94: the peer is the kernel */\n   if(f->rsi && f->rdx && lx_buf_denied(pr, f->rsi, f->rdx, false)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 49 bind: UX/TCP/UDP sockaddr reads (NL already guarded) ----
rep("  case 49: {                                 /* bind(fd, sockaddr, len) — O44; o93: + AF_UNIX; o94: + AF_NETLINK */\n   int fd = (int)f->rdi;\n   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }",
    "  case 49: {                                 /* bind(fd, sockaddr, len) — O44; o93: + AF_UNIX; o94: + AF_NETLINK */\n   int fd = (int)f->rdi;\n   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }\n   if((pr->ep[fd].kind == EP_UX || pr->ep[fd].kind == EP_SOCK_TCP || pr->ep[fd].kind == EP_SOCK_UDP) && f->rsi && lx_buf_denied(pr, f->rsi, f->rdx, false)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 23/270 select/pselect6: sets are read AND written; timeout both ways ----
rep("   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, nw * 8)){ f->rax = (u64)-14; return; } u64* q = (u64*)(uptr)f->rsi; for(u64 i = 0; i < nw; i++) rin[i] = q[i]; }",
    "   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, nw * 8) || lx_buf_denied(pr, f->rsi, nw * 8, false) || lx_buf_denied(pr, f->rsi, nw * 8, true)){ f->rax = (u64)-14; return; }   " + D + " u64* q = (u64*)(uptr)f->rsi; for(u64 i = 0; i < nw; i++) rin[i] = q[i]; }")
rep("   if(f->rdx){ if(!lx_range_ok(pr, f->rdx, nw * 8)){ f->rax = (u64)-14; return; } u64* q = (u64*)(uptr)f->rdx; for(u64 i = 0; i < nw; i++) win[i] = q[i]; }",
    "   if(f->rdx){ if(!lx_range_ok(pr, f->rdx, nw * 8) || lx_buf_denied(pr, f->rdx, nw * 8, false) || lx_buf_denied(pr, f->rdx, nw * 8, true)){ f->rax = (u64)-14; return; }   " + D + " u64* q = (u64*)(uptr)f->rdx; for(u64 i = 0; i < nw; i++) win[i] = q[i]; }")
rep("   if(f->r10){ if(!lx_range_ok(pr, f->r10, nw * 8)){ f->rax = (u64)-14; return; } u64* q = (u64*)(uptr)f->r10; for(u64 i = 0; i < nw; i++) ein[i] = q[i]; }",
    "   if(f->r10){ if(!lx_range_ok(pr, f->r10, nw * 8) || lx_buf_denied(pr, f->r10, nw * 8, false) || lx_buf_denied(pr, f->r10, nw * 8, true)){ f->rax = (u64)-14; return; }   " + D + " u64* q = (u64*)(uptr)f->r10; for(u64 i = 0; i < nw; i++) ein[i] = q[i]; }")
rep("    if(!lx_range_ok(pr, f->r8, 16)){ f->rax = (u64)-14; return; }\n    u64* tv = (u64*)(uptr)f->r8;",
    "    if(!lx_range_ok(pr, f->r8, 16) || lx_buf_denied(pr, f->r8, 16, false) || lx_buf_denied(pr, f->r8, 16, true)){ f->rax = (u64)-14; return; }   " + D + "\n    u64* tv = (u64*)(uptr)f->r8;")
rep("    if(!lx_range_ok(pr, f->r9, 16)){ f->rax = (u64)-14; return; }",
    "    if(!lx_range_ok(pr, f->r9, 16) || lx_buf_denied(pr, f->r9, 16, false)){ f->rax = (u64)-14; return; }   " + D)
rep("    if(bundle[0]){ if(!lx_range_ok(pr, bundle[0], 8)){ f->rax = (u64)-14; return; }",
    "    if(bundle[0]){ if(!lx_range_ok(pr, bundle[0], 8) || lx_buf_denied(pr, bundle[0], 8, false)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 261 futimens / 280 utimensat: times reads ----
rep("   if(f->rsi){\n    if(!lx_range_ok(pr, f->rsi, 32)){ f->rax = (u64)-14; return; }\n    const u64* ts = (const u64*)(uptr)f->rsi;",
    "   if(f->rsi){\n    if(!lx_range_ok(pr, f->rsi, 32) || lx_buf_denied(pr, f->rsi, 32, false)){ f->rax = (u64)-14; return; }   " + D + "\n    const u64* ts = (const u64*)(uptr)f->rsi;")
rep("   if(f->rdx){\n    if(!lx_range_ok(pr, f->rdx, 32)){ f->rax = (u64)-14; return; }\n    const u64* ts = (const u64*)(uptr)f->rdx;",
    "   if(f->rdx){\n    if(!lx_range_ok(pr, f->rdx, 32) || lx_buf_denied(pr, f->rdx, 32, false)){ f->rax = (u64)-14; return; }   " + D + "\n    const u64* ts = (const u64*)(uptr)f->rdx;")

# ---- case 13 rt_sigaction: oact write + act read (32 each) ----
rep("   if(f->rdx){ if(!lx_range_ok(pr, f->rdx, 32)){ f->rax = (u64)-14; return; }",
    "   if(f->rdx){ if(!lx_range_ok(pr, f->rdx, 32) || lx_buf_denied(pr, f->rdx, 32, true)){ f->rax = (u64)-14; return; }   " + D)
rep("   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, 32)){ f->rax = (u64)-14; return; }",
    "   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, 32) || lx_buf_denied(pr, f->rsi, 32, false)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 125 capget: data write (24) ----
rep("   if(f->rsi && lx_range_ok(pr, f->rsi, 24)){ u8* d = (u8*)(uptr)f->rsi; for(int i = 0; i < 24; i++) d[i] = 0; }",
    "   if(f->rsi && lx_range_ok(pr, f->rsi, 24) && !lx_buf_denied(pr, f->rsi, 24, true)){ u8* d = (u8*)(uptr)f->rsi; for(int i = 0; i < 24; i++) d[i] = 0; }   " + D)

# ---- case 131 sigaltstack: oss write + ss read (24 each) ----
rep("   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, 24)){ f->rax = (u64)-14; return; }",
    "   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, 24) || lx_buf_denied(pr, f->rsi, 24, true)){ f->rax = (u64)-14; return; }   " + D)
rep("   if(f->rdi){ if(!lx_range_ok(pr, f->rdi, 24)){ f->rax = (u64)-14; return; }",
    "   if(f->rdi){ if(!lx_range_ok(pr, f->rdi, 24) || lx_buf_denied(pr, f->rdi, 24, false)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 22 pipe: fds write (8) ----
rep("  case 22: case 293: {                        /* pipe / pipe2(fds, flags) */\n   if(!lx_range_ok(pr, f->rdi, 8)){ f->rax = (u64)-14; return; }",
    "  case 22: case 293: {                        /* pipe / pipe2(fds, flags) */\n   if(!lx_range_ok(pr, f->rdi, 8) || lx_buf_denied(pr, f->rdi, 8, true)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 201 time: tloc write (8) ----
rep("   if(f->rdi){ if(!lx_range_ok(pr, f->rdi, 8)){ f->rax = (u64)-14; return; } *(u64*)(uptr)f->rdi = now; }",
    "   if(f->rdi){ if(!lx_range_ok(pr, f->rdi, 8) || lx_buf_denied(pr, f->rdi, 8, true)){ f->rax = (u64)-14; return; } *(u64*)(uptr)f->rdi = now; }   " + D)

# ---- case 123/204 sched_getaffinity: mask write (n) ----
rep("   if(!lx_range_ok(pr, f->rdx, n)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, f->rdx, n) || lx_buf_denied(pr, f->rdx, n, true)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 149 sched_getparam: write (4) ----
rep("   if(lx_range_ok(pr, f->rsi, 4)){ u32* pv = (u32*)(uptr)f->rsi; *pv = 0; f->rax = 0; }",
    "   if(lx_range_ok(pr, f->rsi, 4) && !lx_buf_denied(pr, f->rsi, 4, true)){ u32* pv = (u32*)(uptr)f->rsi; *pv = 0; f->rax = 0; }   " + D)

# ---- case 158 arch_prctl GET_FS: write (8) ----
rep("   if(f->rdi == 0x1003){ if(!lx_range_ok(pr, f->rsi, 8)){ f->rax = (u64)-14; return; } *(u64*)(uptr)f->rsi = pr->lx_fs; f->rax = 0; return; }",
    "   if(f->rdi == 0x1003){ if(!lx_range_ok(pr, f->rsi, 8) || lx_buf_denied(pr, f->rsi, 8, true)){ f->rax = (u64)-14; return; } *(u64*)(uptr)f->rsi = pr->lx_fs; f->rax = 0; return; }   " + D)

# ---- case 55 getsockopt: optlen read+write (4), optval write (4) ----
rep("   if(f->r8 && lx_range_ok(pr, f->r8, 4)){",
    "   if(f->r8 && lx_range_ok(pr, f->r8, 4) && !lx_buf_denied(pr, f->r8, 4, false) && !lx_buf_denied(pr, f->r8, 4, true)){   " + D)
rep("    if(*optlen >= 4 && f->r10 && lx_range_ok(pr, f->r10, 4)){ *(u32*)(uptr)f->r10 = 0; *optlen = 4; }",
    "    if(*optlen >= 4 && f->r10 && lx_range_ok(pr, f->r10, 4) && !lx_buf_denied(pr, f->r10, 4, true)){ *(u32*)(uptr)f->r10 = 0; *optlen = 4; }   " + D)

# ---- case 61 wait4: status write (4) + rusage write (144) ----
rep("   if(f->rsi && lx_range_ok(pr, f->rsi, 4)) *(u32*)(uptr)f->rsi = (u32)wst;",
    "   if(f->rsi && lx_range_ok(pr, f->rsi, 4) && !lx_buf_denied(pr, f->rsi, 4, true)) *(u32*)(uptr)f->rsi = (u32)wst;   " + D)
rep("   if(f->r10 && lx_range_ok(pr, f->r10, 144)){ u8* rb = (u8*)(uptr)f->r10; for(int i = 0; i < 144; i++) rb[i] = 0; }",
    "   if(f->r10 && lx_range_ok(pr, f->r10, 144) && !lx_buf_denied(pr, f->r10, 144, true)){ u8* rb = (u8*)(uptr)f->r10; for(int i = 0; i < 144; i++) rb[i] = 0; }   " + D)

# ---- case 98 getrusage: write (144) ----
rep("   if(f->rsi && lx_range_ok(pr, f->rsi, 144)){ u8* rb = (u8*)(uptr)f->rsi; for(int i = 0; i < 144; i++) rb[i] = 0; }",
    "   if(f->rsi && lx_range_ok(pr, f->rsi, 144) && !lx_buf_denied(pr, f->rsi, 144, true)){ u8* rb = (u8*)(uptr)f->rsi; for(int i = 0; i < 144; i++) rb[i] = 0; }   " + D)

# ---- case 435 clone3: the tail loop reads up to size, so the whole size must be checked ----
rep("   if(!f->rdi || !lx_range_ok(pr, f->rdi, size < 88 ? size : 88)){ f->rax = (u64)-14; return; }",
    "   if(!f->rdi || !lx_range_ok(pr, f->rdi, size) || lx_buf_denied(pr, f->rdi, size, false)){ f->rax = (u64)-14; return; }   " + D + " /* o129: the tail-zero loop reads bytes 88..size, so a partial range check left the tail faulting */")

# ---- case 59 execve: argv/envp arrays are walked entry by entry ----
rep("   if(f->rsi && lx_range_ok(pr, f->rsi, 8)){\n    const u64* arr = (const u64*)(const void*)(uptr)f->rsi;\n    for(int i = 0; i < 1024; i++){\n     u64 pva = arr[i]; if(!pva) break;",
    "   if(f->rsi && lx_range_ok(pr, f->rsi, 8)){\n    const u64* arr = (const u64*)(const void*)(uptr)f->rsi;\n    for(int i = 0; i < 1024; i++){\n     if(!lx_range_ok(pr, f->rsi + (u64)i * 8, 8) || lx_buf_denied(pr, f->rsi + (u64)i * 8, 8, false)) break;   " + D + "\n     u64 pva = arr[i]; if(!pva) break;")
rep("   if(f->rdx && lx_range_ok(pr, f->rdx, 8)){\n    const u64* earr = (const u64*)(const void*)(uptr)f->rdx;\n    for(int i = 0; i < 256; i++){\n     u64 pva = earr[i]; if(!pva) break;",
    "   if(f->rdx && lx_range_ok(pr, f->rdx, 8)){\n    const u64* earr = (const u64*)(const void*)(uptr)f->rdx;\n    for(int i = 0; i < 256; i++){\n     if(!lx_range_ok(pr, f->rdx + (u64)i * 8, 8) || lx_buf_denied(pr, f->rdx + (u64)i * 8, 8, false)) break;   " + D + "\n     u64 pva = earr[i]; if(!pva) break;")

# ---- case 97/160/302 rlimit: out write (16) ----
rep("    if(!lx_range_ok(pr, out, 16)){ f->rax = (u64)-14; return; }",
    "    if(!lx_range_ok(pr, out, 16) || lx_buf_denied(pr, out, 16, true)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 89/267 readlink: both target-write branches ----
rep("      if(bsz > 0x7fffffffULL || !lx_range_ok(pr, bva, bsz)){ f->rax = (u64)-14; return; }",
    "      if(bsz > 0x7fffffffULL || !lx_range_ok(pr, bva, bsz) || lx_buf_denied(pr, bva, bsz, true)){ f->rax = (u64)-14; return; }   " + D)
rep("    if(bsz > 0x7fffffffULL || !lx_range_ok(pr, bva, bsz)){ f->rax = (u64)-14; return; }",
    "    if(bsz > 0x7fffffffULL || !lx_range_ok(pr, bva, bsz) || lx_buf_denied(pr, bva, bsz, true)){ f->rax = (u64)-14; return; }   " + D,
    count=2)

# ---- case 63 uname: write (390) ----
rep("   if(!lx_range_ok(pr, f->rdi, 390)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, f->rdi, 390) || lx_buf_denied(pr, f->rdi, 390, true)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 232/281 epoll_wait: events write (maxev*12) ----
rep("   if(!lx_range_ok(pr, f->rsi, (u64)maxev * 12)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, f->rsi, (u64)maxev * 12) || lx_buf_denied(pr, f->rsi, (u64)maxev * 12, true)){ f->rax = (u64)-14; return; }   " + D)

# ---- clone settid writes (direct derefs, range-only) ----
rep(" if((flags & 0x100000) && ptid_va && lx_range_ok(pr, ptid_va, 4)) *(u32*)(uptr)ptid_va = (u32)ntid;    /* PARENT_SETTID */",
    " if((flags & 0x100000) && ptid_va && lx_range_ok(pr, ptid_va, 4) && !lx_buf_denied(pr, ptid_va, 4, true)) *(u32*)(uptr)ptid_va = (u32)ntid;    /* PARENT_SETTID */   " + D)
rep(" if((flags & 0x1000000) && ctid_va && lx_range_ok(pr, ctid_va, 4)) *(u32*)(uptr)ctid_va = (u32)ntid;  /* CHILD_SETTID */",
    " if((flags & 0x1000000) && ctid_va && lx_range_ok(pr, ctid_va, 4) && !lx_buf_denied(pr, ctid_va, 4, true)) *(u32*)(uptr)ctid_va = (u32)ntid;  /* CHILD_SETTID */   " + D)
rep(" if((flags & 0x100000) && ptid_va && lx_range_ok(par, ptid_va, 4)) *(u32*)(uptr)ptid_va = (u32)ch->tid;   /* CLONE_PARENT_SETTID */",
    " if((flags & 0x100000) && ptid_va && lx_range_ok(par, ptid_va, 4) && !lx_buf_denied(par, ptid_va, 4, true)) *(u32*)(uptr)ptid_va = (u32)ch->tid;   /* CLONE_PARENT_SETTID */   " + D)

# ---- ctid clears at exit/teardown (the o52-exonerated path still faults on PROT_NONE) ----
rep("   if(pr->lx_tid_addr && lx_range_ok(pr, pr->lx_tid_addr, 4)) *(volatile u32*)(uptr)pr->lx_tid_addr = 0;",
    "   if(pr->lx_tid_addr && lx_range_ok(pr, pr->lx_tid_addr, 4) && !lx_buf_denied(pr, pr->lx_tid_addr, 4, true)) *(volatile u32*)(uptr)pr->lx_tid_addr = 0;   " + D,
    count=2)
rep("   for(int i = 0; i < 16; i++) if(lx_thrs[i].used && lx_thrs[i].pr == pr){ if(lx_thrs[i].ctid && lx_range_ok(pr, lx_thrs[i].ctid, 4)) *(volatile u32*)(uptr)lx_thrs[i].ctid = 0; sched_kill(lx_thrs[i].tid, code); }",
    "   for(int i = 0; i < 16; i++) if(lx_thrs[i].used && lx_thrs[i].pr == pr){ if(lx_thrs[i].ctid && lx_range_ok(pr, lx_thrs[i].ctid, 4) && !lx_buf_denied(pr, lx_thrs[i].ctid, 4, true)) *(volatile u32*)(uptr)lx_thrs[i].ctid = 0; sched_kill(lx_thrs[i].tid, code); }   " + D)

open(P, "w").write(s)
print("stage 2 written")
