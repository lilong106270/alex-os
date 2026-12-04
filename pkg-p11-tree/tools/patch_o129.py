#!/usr/bin/env python3
"""o129: write-through hardening sweep. Every replacement is anchored and
asserted; the script aborts on any miss so a silent no-op is impossible."""
import sys

P = "src/process.c"
s = open(P).read()

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"anchor miss ({n} != {count}): {old[:110]!r}"
    s = s.replace(old, new)

D = "/* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */"

# ---- helpers: path strings (covers every lx_copy_str / precheck caller) ----
rep("  if(!lx_range_ok(pr, va + i, 1)) return false;\n  char c = *(const char*)(uptr)(va + i);",
    "  if(!lx_range_ok(pr, va + i, 1) || lx_buf_denied(pr, va + i, 1, false)) return false;   " + D + "\n  char c = *(const char*)(uptr)(va + i);")
rep("  if(!lx_range_ok(pr, pva + (u64)i, 1)) return -14;",
    "  if(!lx_range_ok(pr, pva + (u64)i, 1) || lx_buf_denied(pr, pva + (u64)i, 1, false)) return -14;   " + D)

# ---- case 43 accept: check BEFORE allocating / dequeuing ----
rep("    int pi = u->pend[u->ph]; u->ph = (u->ph + 1) % UX_PEND; u->pcnt--;",
    "    if(f->rsi && f->rdx && (lx_buf_denied(pr, f->rsi, 110, true) || lx_buf_denied(pr, f->rdx, 4, true))){ f->rax = (u64)-14; return; }   " + D + "\n    int pi = u->pend[u->ph]; u->ph = (u->ph + 1) % UX_PEND; u->pcnt--;")
rep("   int slot = net_tcp_slot_accept(pr->ep[fd].vfd, 2000);",
    "   if(f->rsi && f->rdx && (lx_buf_denied(pr, f->rsi, 16, true) || lx_buf_denied(pr, f->rdx, 4, true))){ f->rax = (u64)-14; return; }   " + D + "\n   int slot = net_tcp_slot_accept(pr->ep[fd].vfd, 2000);")

# ---- case 51 getsockname: inner denied checks, one per branch ----
rep("     nl_t* nl = &nls[pr->ep[fd].vfd]; u8* sa = (u8*)(uptr)f->rsi;",
    "     if(lx_buf_denied(pr, f->rsi, 12, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n     nl_t* nl = &nls[pr->ep[fd].vfd]; u8* sa = (u8*)(uptr)f->rsi;")
rep("     ux_t* u = &uxs[pr->ep[fd].vfd]; u8* sa = (u8*)(uptr)f->rsi;",
    "     if(lx_buf_denied(pr, f->rsi, 110, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n     ux_t* u = &uxs[pr->ep[fd].vfd]; u8* sa = (u8*)(uptr)f->rsi;")
rep("     const char* op = upairs[pr->ep[fd].vfd].own[pr->ep[fd].pipe & 1]; u8* sa = (u8*)(uptr)f->rsi;",
    "     if(lx_buf_denied(pr, f->rsi, 110, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n     const char* op = upairs[pr->ep[fd].vfd].own[pr->ep[fd].pipe & 1]; u8* sa = (u8*)(uptr)f->rsi;")
rep("    u8* sa = (u8*)(uptr)f->rsi;\n    sa[0] = 2; sa[1] = 0; sa[2] = (u8)(lp >> 8);",
    "    if(lx_buf_denied(pr, f->rsi, 16, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n    u8* sa = (u8*)(uptr)f->rsi;\n    sa[0] = 2; sa[1] = 0; sa[2] = (u8)(lp >> 8);")

# ---- case 52 getpeername: extend the EFAULT-structured conditions ----
rep("    if(!lx_range_ok(pr, f->rsi, 12) || !lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }\n    u8* sa = (u8*)(uptr)f->rsi;\n    sa[0] = 16;",
    "    if(!lx_range_ok(pr, f->rsi, 12) || !lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rsi, 12, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n    u8* sa = (u8*)(uptr)f->rsi;\n    sa[0] = 16;")
rep("    if(!lx_range_ok(pr, f->rsi, 110) || !lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }\n    ux_t* u = &uxs[pr->ep[fd].vfd]; u8* sa = (u8*)(uptr)f->rsi;",
    "    if(!lx_range_ok(pr, f->rsi, 110) || !lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rsi, 110, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n    ux_t* u = &uxs[pr->ep[fd].vfd]; u8* sa = (u8*)(uptr)f->rsi;")
rep("    if(!lx_range_ok(pr, f->rsi, 110) || !lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }\n    u8* sa2 = (u8*)(uptr)f->rsi; sa2[0] = 1; sa2[1] = 0;",
    "    if(!lx_range_ok(pr, f->rsi, 110) || !lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rsi, 110, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n    u8* sa2 = (u8*)(uptr)f->rsi; sa2[0] = 1; sa2[1] = 0;")
rep("   if(!lx_range_ok(pr, f->rsi, 16) || !lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }\n   u32 ip = 0; u16 port = 0;",
    "   if(!lx_range_ok(pr, f->rsi, 16) || !lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rsi, 16, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n   u32 ip = 0; u16 port = 0;")

# ---- case 45 recvfrom: data buffers (write) + addr branches ----
rep("    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n    ep_t* e = &pr->ep[fd]; nl_t* nl = &nls[e->vfd];",
    "    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n    if(lx_buf_denied(pr, f->rsi, f->rdx, true)){ f->rax = (u64)-14; return; }   " + D + "\n    ep_t* e = &pr->ep[fd]; nl_t* nl = &nls[e->vfd];")
rep("    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n    ep_t* ue = &pr->ep[fd];",
    "    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n    if(lx_buf_denied(pr, f->rsi, f->rdx, true)){ f->rax = (u64)-14; return; }   " + D + "\n    ep_t* ue = &pr->ep[fd];")
rep("    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n    char sender[108];",
    "    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n    if(lx_buf_denied(pr, f->rsi, f->rdx, true)){ f->rax = (u64)-14; return; }   " + D + "\n    char sender[108];")
rep("   if(pr->ep[fd].kind != EP_SOCK_TCP && pr->ep[fd].kind != EP_SOCK_UDP){ f->rax = (u64)-9; return; }\n   if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n   if(pr->ep[fd].kind == EP_SOCK_TCP){\n    int n = net_tcp_conn_read(pr->ep[fd].vfd, (u8*)(uptr)f->rsi, (u32)f->rdx, 300);",
    "   if(pr->ep[fd].kind != EP_SOCK_TCP && pr->ep[fd].kind != EP_SOCK_UDP){ f->rax = (u64)-9; return; }\n   if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n   if(lx_buf_denied(pr, f->rsi, f->rdx, true)){ f->rax = (u64)-14; return; }   " + D + "\n   if(pr->ep[fd].kind == EP_SOCK_TCP){\n    int n = net_tcp_conn_read(pr->ep[fd].vfd, (u8*)(uptr)f->rsi, (u32)f->rdx, 300);")
rep("    if(f->r8 && f->r9 && lx_range_ok(pr, f->r8, 12) && lx_range_ok(pr, f->r9, 4)){",
    "    if(f->r8 && f->r9 && lx_range_ok(pr, f->r8, 12) && lx_range_ok(pr, f->r9, 4)){\n     if(lx_buf_denied(pr, f->r8, 12, true) || lx_buf_denied(pr, f->r9, 4, true)){ f->rax = (u64)-14; return; }   " + D)
rep("    if(f->r8 && f->r9 && lx_range_ok(pr, f->r8, 110) && lx_range_ok(pr, f->r9, 4)){",
    "    if(f->r8 && f->r9 && lx_range_ok(pr, f->r8, 110) && lx_range_ok(pr, f->r9, 4)){\n     if(lx_buf_denied(pr, f->r8, 110, true) || lx_buf_denied(pr, f->r9, 4, true)){ f->rax = (u64)-14; return; }   " + D)
rep("   if(f->r8 && f->r9 && lx_range_ok(pr, f->r8, 16) && lx_range_ok(pr, f->r9, 4)){",
    "   if(f->r8 && f->r9 && lx_range_ok(pr, f->r8, 16) && lx_range_ok(pr, f->r9, 4)){\n    if(lx_buf_denied(pr, f->r8, 16, true) || lx_buf_denied(pr, f->r9, 4, true)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 44 sendto: data buffer (read) at top + sockaddr reads ----
rep("  case 44: {                                 /* sendto(fd, buf, len, flags=r10, addr=r8, addrlen=r9) — O44; o94: + AF_NETLINK */\n   int fd = (int)f->rdi;\n   if(fd < 0 || fd > 1023){ f->rax = (u64)-9; return; }",
    "  case 44: {                                 /* sendto(fd, buf, len, flags=r10, addr=r8, addrlen=r9) — O44; o94: + AF_NETLINK */\n   int fd = (int)f->rdi;\n   if(fd < 0 || fd > 1023){ f->rax = (u64)-9; return; }\n   if(f->rsi && lx_buf_denied(pr, f->rsi, f->rdx, false)){ f->rax = (u64)-14; return; }   " + D)
rep("    if(!lx_range_ok(pr, f->r8, 16)){ f->rax = (u64)-14; return; }\n    const u8* sa = (const u8*)(uptr)f->r8;",
    "    if(!lx_range_ok(pr, f->r8, 16)){ f->rax = (u64)-14; return; }\n    if(lx_buf_denied(pr, f->r8, 16, false)){ f->rax = (u64)-14; return; }   " + D + "\n    const u8* sa = (const u8*)(uptr)f->r8;")
rep("   if(pr->ep[fd].kind == EP_UNIX){ if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; } f->rax = (u64)lx_upair_write_all(pr, &pr->ep[fd], (const u8*)(uptr)f->rsi, f->rdx, (f->r10 & 0x40) != 0); return; }   /* o91: Rust std's child writes its exec errno through sendto */",
    "   if(pr->ep[fd].kind == EP_UNIX){ if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; } if(lx_buf_denied(pr, f->rsi, f->rdx, false)){ f->rax = (u64)-14; return; } f->rax = (u64)lx_upair_write_all(pr, &pr->ep[fd], (const u8*)(uptr)f->rsi, f->rdx, (f->r10 & 0x40) != 0); return; }   /* o91: Rust std's child writes its exec errno through sendto */")

# ---- case 17/18 pread/pwrite: direction follows the syscall ----
rep("    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n    lxmfd_t* m = &lx_mfds[pr->ep[fd].vfd];",
    "    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n    if(lx_buf_denied(pr, f->rsi, f->rdx, f->rax == 17)){ f->rax = (u64)-14; return; }   " + D + "\n    lxmfd_t* m = &lx_mfds[pr->ep[fd].vfd];")
rep("   if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n   int vfd = pr->ep[fd].vfd;",
    "   if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n   if(lx_buf_denied(pr, f->rsi, f->rdx, f->rax == 17)){ f->rax = (u64)-14; return; }   " + D + "\n   int vfd = pr->ep[fd].vfd;")

# ---- case 19/20 readv/writev: iov array + each iov buffer ----
rep("   if(f->rdx > 64 || !lx_range_ok(pr, f->rsi, f->rdx * 16)){ f->rax = (u64)-14; return; }",
    "   if(f->rdx > 64 || !lx_range_ok(pr, f->rsi, f->rdx * 16) || lx_buf_denied(pr, f->rsi, f->rdx * 16, false)){ f->rax = (u64)-14; return; }   " + D)
rep("    if(!lx_range_ok(pr, ptr, ln)){ f->rax = total ? total : (u64)-14; return; }",
    "    if(!lx_range_ok(pr, ptr, ln) || lx_buf_denied(pr, ptr, ln, !wr)){ f->rax = total ? total : (u64)-14; return; }   " + D)

# ---- case 7 ppoll: fds array + timespec ----
rep("   if(nfd > 0 && !lx_range_ok(pr, f->rdi, (u64)nfd * 8)){ f->rax = (u64)-14; return; }",
    "   if(nfd > 0 && (!lx_range_ok(pr, f->rdi, (u64)nfd * 8) || lx_buf_denied(pr, f->rdi, (u64)nfd * 8, false))){ f->rax = (u64)-14; return; }   " + D)
rep("    if(!lx_range_ok(pr, f->rdx, 16)){ f->rax = (u64)-14; return; }\n    ms = (long)(*(u64*)(uptr)f->rdx) * 1000",
    "    if(!lx_range_ok(pr, f->rdx, 16) || lx_buf_denied(pr, f->rdx, 16, false)){ f->rax = (u64)-14; return; }   " + D + "\n    ms = (long)(*(u64*)(uptr)f->rdx) * 1000")

# ---- case 233 epoll_ctl, 282 signalfd, 286 timerfd_settime ----
rep("   if(!f->r10 || !lx_range_ok(pr, f->r10, 12)){ f->rax = (u64)-14; return; }",
    "   if(!f->r10 || !lx_range_ok(pr, f->r10, 12) || lx_buf_denied(pr, f->r10, 12, false)){ f->rax = (u64)-14; return; }   " + D)
rep("   if(!lx_range_ok(pr, f->rsi, 8)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, f->rsi, 8) || lx_buf_denied(pr, f->rsi, 8, false)){ f->rax = (u64)-14; return; }   " + D)
rep("   if(!lx_range_ok(pr, f->rdx, 32)){ f->rax = (u64)-14; return; }\n   lxtfd_t* tf = &lx_tfds[pr->ep[fd].vfd];",
    "   if(!lx_range_ok(pr, f->rdx, 32) || lx_buf_denied(pr, f->rdx, 32, false)){ f->rax = (u64)-14; return; }   " + D + "\n   lxtfd_t* tf = &lx_tfds[pr->ep[fd].vfd];")

# ---- case 202 futex: word (read) + both timeout reads ----
rep("   if(!lx_range_ok(pr, f->rdi, 4)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, f->rdi, 4) || lx_buf_denied(pr, f->rdi, 4, false)){ f->rax = (u64)-14; return; }   " + D)
rep("    if(f->r10 && lx_range_ok(pr, f->r10, 16)){",
    "    if(f->r10 && lx_range_ok(pr, f->r10, 16) && !lx_buf_denied(pr, f->r10, 16, false)){",
    count=3)

# ---- case 14 rt_sigprocmask: oset write + set read ----
rep("   if(f->rdx){ if(!lx_range_ok(pr, f->rdx, 8)){ f->rax = (u64)-14; return; }",
    "   if(f->rdx){ if(!lx_range_ok(pr, f->rdx, 8) || lx_buf_denied(pr, f->rdx, 8, true)){ f->rax = (u64)-14; return; }   " + D)
rep("   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, 8)){ f->rax = (u64)-14; return; }",
    "   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, 8) || lx_buf_denied(pr, f->rsi, 8, false)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 128 rt_sigtimedwait: set read + timeout read + siginfo write ----
rep("   if(!lx_range_ok(pr, f->rdi, 8)){ f->rax = (u64)-14; return; }\n   u64 want = *(u64*)(uptr)f->rdi;",
    "   if(!lx_range_ok(pr, f->rdi, 8) || lx_buf_denied(pr, f->rdi, 8, false)){ f->rax = (u64)-14; return; }   " + D + "\n   u64 want = *(u64*)(uptr)f->rdi;")
rep("   if(f->rdx){ if(!lx_range_ok(pr, f->rdx, 16)){ f->rax = (u64)-14; return; } u64* ts = (u64*)(uptr)f->rdx;",
    "   if(f->rdx){ if(!lx_range_ok(pr, f->rdx, 16) || lx_buf_denied(pr, f->rdx, 16, false)){ f->rax = (u64)-14; return; }   " + D + " u64* ts = (u64*)(uptr)f->rdx;")
rep("      if(!lx_range_ok(pr, f->rsi, 128)){ f->rax = (u64)-14; return; }",
    "      if(!lx_range_ok(pr, f->rsi, 128) || lx_buf_denied(pr, f->rsi, 128, true)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 127 rt_sigpending: write ----
rep("   if(!lx_range_ok(pr, f->rdi, 8)){ f->rax = (u64)-14; return; }\n   lxthr_t* lt = lx_cur_thr();",
    "   if(!lx_range_ok(pr, f->rdi, 8) || lx_buf_denied(pr, f->rdi, 8, true)){ f->rax = (u64)-14; return; }   " + D + "\n   lxthr_t* lt = lx_cur_thr();")

# ---- case 222 timer_create: sigevent read (first 8 used) + timerid write ----
rep("   if(!lx_range_ok(pr, f->rsi, 64)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, f->rsi, 64) || lx_buf_denied(pr, f->rsi, 8, false)){ f->rax = (u64)-14; return; }   " + D)
rep("   *(u32*)(uptr)f->rdx = (u32)(slot + 1);",
    "   if(lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n   *(u32*)(uptr)f->rdx = (u32)(slot + 1);")

# ---- case 46 sendmsg / 47 recvmsg: msghdr + iov entries + buffers ----
rep("   if(!lx_range_ok(pr, f->rsi, 56)){ f->rax = (u64)-14; return; }\n   const u64* mh = (const u64*)(uptr)f->rsi;",
    "   if(!lx_range_ok(pr, f->rsi, 56) || lx_buf_denied(pr, f->rsi, 56, false)){ f->rax = (u64)-14; return; }   " + D + "\n   const u64* mh = (const u64*)(uptr)f->rsi;")
rep("   if(!lx_range_ok(pr, f->rsi, 56)){ f->rax = (u64)-14; return; }\n   u64* mh = (u64*)(uptr)f->rsi;",
    "   if(!lx_range_ok(pr, f->rsi, 56) || lx_buf_denied(pr, f->rsi, 56, false) || lx_buf_denied(pr, f->rsi, 56, true)){ f->rax = (u64)-14; return; }   " + D + "\n   u64* mh = (u64*)(uptr)f->rsi;")
rep("    if(!lx_range_ok(pr, iovva + i * 16, 16)){ f->rax = (u64)-14; return; }",
    "    if(!lx_range_ok(pr, iovva + i * 16, 16) || lx_buf_denied(pr, iovva + i * 16, 16, false)){ f->rax = (u64)-14; return; }   " + D,
    count=2)
rep("    if(!lx_range_ok(pr, ctlva, 16)){ f->rax = (u64)-14; return; }",
    "    if(!lx_range_ok(pr, ctlva, 16) || lx_buf_denied(pr, ctlva, 16, false)){ f->rax = (u64)-14; return; }   " + D)
rep("    if(!lx_range_ok(pr, ctlva + 16, (u64)npass * 4)){ f->rax = (u64)-14; return; }",
    "    if(!lx_range_ok(pr, ctlva + 16, (u64)npass * 4) || lx_buf_denied(pr, ctlva + 16, (u64)npass * 4, false)){ f->rax = (u64)-14; return; }   " + D)
# 46: iov data buffers are read (send path); guard once per iov before the kind branches
rep("   ep_t* e = &pr->ep[fd];\n   /* o98: SCM_RIGHTS, socketpair ends only (v1). Validate the whole",
    "   for(u64 i = 0; i < niov; i++) if(lx_buf_denied(pr, iovp[i], iovl[i], false)){ f->rax = (u64)-14; return; }   " + D + "\n   ep_t* e = &pr->ep[fd];\n   /* o98: SCM_RIGHTS, socketpair ends only (v1). Validate the whole")
# 47: iov data buffers are written (recv path); guard once per iov before the kind branches
rep("   ep_t* e = &pr->ep[fd];\n   long n = -9; u32 outflags = 0;",
    "   for(u64 i = 0; i < niov; i++) if(lx_buf_denied(pr, iovp[i], iovl[i], true)){ f->rax = (u64)-14; return; }   " + D + "\n   ep_t* e = &pr->ep[fd];\n   long n = -9; u32 outflags = 0;")
# 47: cmsghdr writeback + name buffers (skip on denied, never fault)
rep("        else if(!lx_range_ok(pr, ctlva, 20)){ if(pk == 0) upairs[pp].refs[pe]--; else lx_mfd_unref(pp); pr->ep[nfd].kind = EP_EMPTY; outflags |= 0x08; mh[5] = 0; }",
    "        else if(!lx_range_ok(pr, ctlva, 20) || lx_buf_denied(pr, ctlva, 20, true)){ if(pk == 0) upairs[pp].refs[pe]--; else lx_mfd_unref(pp); pr->ep[nfd].kind = EP_EMPTY; outflags |= 0x08; mh[5] = 0; }   " + D)
rep("     if(nameva && namelen && lx_range_ok(pr, nameva, 12)){",
    "     if(nameva && namelen && lx_range_ok(pr, nameva, 12) && !lx_buf_denied(pr, nameva, 12, true)){")
rep("   if(nameva && namelen && lx_range_ok(pr, nameva, namelen)){",
    "   if(nameva && namelen && lx_range_ok(pr, nameva, namelen) && !lx_buf_denied(pr, nameva, namelen, true)){")
# 47: UX-branch iov writes are covered by the per-iov guard above; the two
# per-chunk range checks in the UX tail get the same treatment for safety
rep("      if(!lx_range_ok(pr, iovp[i], take)){ f->rax = (u64)-14; return; }",
    "      if(!lx_range_ok(pr, iovp[i], take) || lx_buf_denied(pr, iovp[i], take, true)){ f->rax = (u64)-14; return; }   " + D,
    count=2)

# ---- case 118/120 getresuid/getresgid: three int writes ----
rep("   if(!lx_range_ok(pr, f->rdi, 4) || !lx_range_ok(pr, f->rsi, 4) || !lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, f->rdi, 4) || !lx_range_ok(pr, f->rsi, 4) || !lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rdi, 4, true) || lx_buf_denied(pr, f->rsi, 4, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D,
    count=2)

# ---- case 96 gettimeofday, 35 nanosleep, 230 clock_nanosleep, 99 sysinfo ----
rep("   if(f->rdi){ if(!lx_range_ok(pr, f->rdi, 16)){ f->rax = (u64)-14; return; }",
    "   if(f->rdi){ if(!lx_range_ok(pr, f->rdi, 16) || lx_buf_denied(pr, f->rdi, 16, true)){ f->rax = (u64)-14; return; }   " + D)
rep("   if(!lx_range_ok(pr, f->rdi, 16)){ f->rax = (u64)-14; return; }\n   u64* tq = (u64*)(uptr)f->rdi;",
    "   if(!lx_range_ok(pr, f->rdi, 16) || lx_buf_denied(pr, f->rdi, 16, false)){ f->rax = (u64)-14; return; }   " + D + "\n   u64* tq = (u64*)(uptr)f->rdi;")
rep("     if(f->rsi && lx_range_ok(pr, f->rsi, 16)){",
    "     if(f->rsi && lx_range_ok(pr, f->rsi, 16) && !lx_buf_denied(pr, f->rsi, 16, true)){")
rep("   if(!lx_range_ok(pr, f->rdx, 16)){ f->rax = (u64)-14; return; }\n   u64* tq = (u64*)(uptr)f->rdx;",
    "   if(!lx_range_ok(pr, f->rdx, 16) || lx_buf_denied(pr, f->rdx, 16, false)){ f->rax = (u64)-14; return; }   " + D + "\n   u64* tq = (u64*)(uptr)f->rdx;")
# NOTE: the futex rep above (count=3) already matched this line too (its
# 4-space pattern is a substring of this 5-space line) and added a
# READ-direction check; the rem buffer is write-only, so upgrade it to WRITE.
rep("     if(f->r10 && lx_range_ok(pr, f->r10, 16) && !lx_buf_denied(pr, f->r10, 16, false)){\n      u64 remt = dl - sched_ticks_count();",
    "     if(f->r10 && lx_range_ok(pr, f->r10, 16) && !lx_buf_denied(pr, f->r10, 16, true)){\n      u64 remt = dl - sched_ticks_count();")
rep("   if(!lx_range_ok(pr, f->rdi, 112)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, f->rdi, 112) || lx_buf_denied(pr, f->rdi, 112, true)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 36 getitimer, 38 setitimer ----
rep("   if(!lx_range_ok(pr, f->rsi, 32)){ f->rax = (u64)-14; return; }\n   lx_itimer_t* t = &pr->lx_it[which];",
    "   if(!lx_range_ok(pr, f->rsi, 32) || lx_buf_denied(pr, f->rsi, 32, true)){ f->rax = (u64)-14; return; }   " + D + "\n   lx_itimer_t* t = &pr->lx_it[which];")
rep("    if(!lx_range_ok(pr, f->rsi, 32)){ f->rax = (u64)-14; return; }\n    u64* nv = (u64*)(uptr)f->rsi;",
    "    if(!lx_range_ok(pr, f->rsi, 32) || lx_buf_denied(pr, f->rsi, 32, false)){ f->rax = (u64)-14; return; }   " + D + "\n    u64* nv = (u64*)(uptr)f->rsi;")
rep("    if(!lx_range_ok(pr, f->rdx, 32)){ f->rax = (u64)-14; return; }\n    u64* o = (u64*)(uptr)f->rdx;",
    "    if(!lx_range_ok(pr, f->rdx, 32) || lx_buf_denied(pr, f->rdx, 32, true)){ f->rax = (u64)-14; return; }   " + D + "\n    u64* o = (u64*)(uptr)f->rdx;")

# ---- case 287 timerfd_gettime, 224 timer_gettime, 223 timer_settime ----
rep("   if(!lx_range_ok(pr, f->rsi, 32)){ f->rax = (u64)-14; return; }\n   lxtfd_t* tf = &lx_tfds[pr->ep[fd].vfd];",
    "   if(!lx_range_ok(pr, f->rsi, 32) || lx_buf_denied(pr, f->rsi, 32, true)){ f->rax = (u64)-14; return; }   " + D + "\n   lxtfd_t* tf = &lx_tfds[pr->ep[fd].vfd];")
rep("   if(!lx_range_ok(pr, f->rsi, 32)){ f->rax = (u64)-14; return; }\n   lx_ptimer_t* t = &pr->lx_pt[id - 1];",
    "   if(!lx_range_ok(pr, f->rsi, 32) || lx_buf_denied(pr, f->rsi, 32, true)){ f->rax = (u64)-14; return; }   " + D + "\n   lx_ptimer_t* t = &pr->lx_pt[id - 1];")
rep("   if(!lx_range_ok(pr, f->rdx, 32)){ f->rax = (u64)-14; return; }\n   u64* nv = (u64*)(uptr)f->rdx;",
    "   if(!lx_range_ok(pr, f->rdx, 32) || lx_buf_denied(pr, f->rdx, 32, false)){ f->rax = (u64)-14; return; }   " + D + "\n   u64* nv = (u64*)(uptr)f->rdx;")
rep("   if(f->r10){\n    if(!lx_range_ok(pr, f->r10, 32)){ f->rax = (u64)-14; return; }\n    u64* o = (u64*)(uptr)f->r10;",
    "   if(f->r10){\n    if(!lx_range_ok(pr, f->r10, 32) || lx_buf_denied(pr, f->r10, 32, true)){ f->rax = (u64)-14; return; }   " + D + "\n    u64* o = (u64*)(uptr)f->r10;")

# ---- case 53 socketpair: two int writes ----
rep("   if(!lx_range_ok(pr, f->r10, 8)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, f->r10, 8) || lx_buf_denied(pr, f->r10, 8, true)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 42 connect / 49 bind: sockaddr reads ----
rep("   if(pr->ep[fd].kind == EP_UNIX){ f->rax = (u64)-106; return; }   /* already connected */",
    "   if(f->rsi && f->rdx && lx_buf_denied(pr, f->rsi, f->rdx, false)){ f->rax = (u64)-14; return; }   " + D + "\n   if(pr->ep[fd].kind == EP_UNIX){ f->rax = (u64)-106; return; }   /* already connected */")
rep("    if(!lx_range_ok(pr, f->rsi, 12)){ f->rax = (u64)-14; return; }\n    const u8* sa = (const u8*)(uptr)f->rsi;",
    "    if(!lx_range_ok(pr, f->rsi, 12) || lx_buf_denied(pr, f->rsi, 12, false)){ f->rax = (u64)-14; return; }   " + D + "\n    const u8* sa = (const u8*)(uptr)f->rsi;")

# ---- case 217 getdents64: dirent writes ----
rep("   if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n   u8* out = (u8*)(uptr)f->rsi; u64 cap = f->rdx; u64 done = 0;",
    "   if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }\n   if(lx_buf_denied(pr, f->rsi, f->rdx, true)){ f->rax = (u64)-14; return; }   " + D + "\n   u8* out = (u8*)(uptr)f->rsi; u64 cap = f->rdx; u64 done = 0;")

# ---- case 4/6 stat, 5/262 fstat, 332 statx: statbuf writes + empty-path reads ----
rep("   if(!lx_range_ok(pr, f->rsi, 144)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, f->rsi, 144) || lx_buf_denied(pr, f->rsi, 144, true)){ f->rax = (u64)-14; return; }   " + D)
rep("       if(!lx_range_ok(pr, bufva, 144)){ f->rax = (u64)-14; return; }",
    "       if(!lx_range_ok(pr, bufva, 144) || lx_buf_denied(pr, bufva, 144, true)){ f->rax = (u64)-14; return; }   " + D)
rep("   if(!lx_range_ok(pr, bufva, 256)){ f->rax = (u64)-14; return; }",
    "   if(!lx_range_ok(pr, bufva, 256) || lx_buf_denied(pr, bufva, 256, true)){ f->rax = (u64)-14; return; }   " + D)
rep("    bool empty = lx_range_ok(pr, f->rsi, 1) && *p == 0;",
    "    bool empty = lx_range_ok(pr, f->rsi, 1) && !lx_buf_denied(pr, f->rsi, 1, false) && *p == 0;   " + D)
rep("   if(lx_range_ok(pr, f->rsi, 1) && *p == 0){",
    "   if(lx_range_ok(pr, f->rsi, 1) && !lx_buf_denied(pr, f->rsi, 1, false) && *p == 0){   " + D)

# ---- case 437 openat2: open_how read ----
rep("    if(f->r10 < 24 || !lx_range_ok(pr, f->rdx, 24)){ f->rax = (u64)-22; return; }",
    "    if(f->r10 < 24 || !lx_range_ok(pr, f->rdx, 24)){ f->rax = (u64)-22; return; }\n    if(lx_buf_denied(pr, f->rdx, 24, false)){ f->rax = (u64)-14; return; }   " + D)

# ---- case 16 ioctl: per-request guards (direction follows the request) ----
ioctls = [
    ("     if(!lx_range_ok(pr, f->rdx, 80)){ f->rax = (u64)-14; return; }", 80, True),    # SEAT_POLL write
    ("    if(!lx_range_ok(pr, f->rdx, 64)){ f->rax = (u64)-14; return; }", 64, False),   # PRESENT read
    ("     if(!lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }\n     *(u32*)(uptr)f->rdx = (u32)e->vfd;", 4, True),  # TIOCGPTN write
    ("     if(!lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }\n     P->unlocked = (*(int*)(uptr)f->rdx == 0);", 4, False),  # TIOCSPTLCK read
]
for old, n, w in ioctls:
    rep(old, old + f"\n     if(lx_buf_denied(pr, f->rdx, {n}, {str(w).lower()})){{ f->rax = (u64)-14; return; }}   " + D)
# TCGETS/TCSETS/WINSZ/PGRP (pty + tty), FIONBIO/FIONREAD, TIOCOUTQ/SIOCATMARK
rep("    if(rq == 0x5401){                                         /* TCGETS on a pty: slot blob or the cooked default */\n     if(!lx_range_ok(pr, f->rdx, 36)){ f->rax = (u64)-14; return; }",
    "    if(rq == 0x5401){                                         /* TCGETS on a pty: slot blob or the cooked default */\n     if(!lx_range_ok(pr, f->rdx, 36) || lx_buf_denied(pr, f->rdx, 36, true)){ f->rax = (u64)-14; return; }   " + D)
rep("    if(rq == 0x5402 || rq == 0x5403 || rq == 0x5404){         /* TCSETS[W/F] on a pty */\n     if(!lx_range_ok(pr, f->rdx, 36)){ f->rax = (u64)-14; return; }",
    "    if(rq == 0x5402 || rq == 0x5403 || rq == 0x5404){         /* TCSETS[W/F] on a pty */\n     if(!lx_range_ok(pr, f->rdx, 36) || lx_buf_denied(pr, f->rdx, 36, false)){ f->rax = (u64)-14; return; }   " + D)
rep("    if(!lx_range_ok(pr, f->rdx, 36)){ f->rax = (u64)-14; return; }\n    if(pr->lx_termios_set){ u8* t = (u8*)(uptr)f->rdx;",
    "    if(!lx_range_ok(pr, f->rdx, 36) || lx_buf_denied(pr, f->rdx, 36, true)){ f->rax = (u64)-14; return; }   " + D + "\n    if(pr->lx_termios_set){ u8* t = (u8*)(uptr)f->rdx;")
rep("    if(!lx_range_ok(pr, f->rdx, 36)){ f->rax = (u64)-14; return; }\n    u8* t = (u8*)(uptr)f->rdx; for(int i = 0; i < 36; i++) pr->lx_termios[i] = t[i];",
    "    if(!lx_range_ok(pr, f->rdx, 36) || lx_buf_denied(pr, f->rdx, 36, false)){ f->rax = (u64)-14; return; }   " + D + "\n    u8* t = (u8*)(uptr)f->rdx; for(int i = 0; i < 36; i++) pr->lx_termios[i] = t[i];")
rep("    u16* ws = (u16*)(uptr)f->rdx; ws[0] = P->ws_row ? P->ws_row : 24;",
    "    if(lx_buf_denied(pr, f->rdx, 8, true)){ f->rax = (u64)-14; return; }   " + D + "\n    u16* ws = (u16*)(uptr)f->rdx; ws[0] = P->ws_row ? P->ws_row : 24;")
rep("    u16* ws = (u16*)(uptr)f->rdx; P->ws_row = ws[0]; P->ws_col = ws[1];",
    "    if(lx_buf_denied(pr, f->rdx, 8, false)){ f->rax = (u64)-14; return; }   " + D + "\n    u16* ws = (u16*)(uptr)f->rdx; P->ws_row = ws[0]; P->ws_col = ws[1];")
rep("    u16* ws = (u16*)(uptr)f->rdx; ws[0] = pr->lx_ws_row ? pr->lx_ws_row : 24;",
    "    if(lx_buf_denied(pr, f->rdx, 8, true)){ f->rax = (u64)-14; return; }   " + D + "\n    u16* ws = (u16*)(uptr)f->rdx; ws[0] = pr->lx_ws_row ? pr->lx_ws_row : 24;")
rep("    u16* ws = (u16*)(uptr)f->rdx; pr->lx_ws_row = ws[0]; pr->lx_ws_col = ws[1];",
    "    if(lx_buf_denied(pr, f->rdx, 8, false)){ f->rax = (u64)-14; return; }   " + D + "\n    u16* ws = (u16*)(uptr)f->rdx; pr->lx_ws_row = ws[0]; pr->lx_ws_col = ws[1];")
rep("     if(!lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }\n     *(int*)(uptr)f->rdx = pr->lx_pgid; f->rax = 0; return;",
    "     if(!lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n     *(int*)(uptr)f->rdx = pr->lx_pgid; f->rax = 0; return;")
rep("    if(!lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }\n    *(int*)(uptr)f->rdx = pr->lx_pgid; f->rax = 0; return;\n   }\n   if(f->rsi == 0x5410){",
    "    if(!lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n    *(int*)(uptr)f->rdx = pr->lx_pgid; f->rax = 0; return;\n   }\n   if(f->rsi == 0x5410){")
rep("    pr->ep[fd].nb = (*(int*)(uptr)f->rdx != 0); f->rax = 0; return;",
    "    if(lx_buf_denied(pr, f->rdx, 4, false)){ f->rax = (u64)-14; return; }   " + D + "\n    pr->ep[fd].nb = (*(int*)(uptr)f->rdx != 0); f->rax = 0; return;")
rep("    if(!lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }\n    int av = 0; ep_t* e = &pr->ep[fd];",
    "    if(!lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n    int av = 0; ep_t* e = &pr->ep[fd];")
# TIOCOUTQ + SIOCATMARK share the exact write-0 line: both are WRITE 4
rep("    *(int*)(uptr)f->rdx = 0; f->rax = 0; return;",
    "    if(lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   " + D + "\n    *(int*)(uptr)f->rdx = 0; f->rax = 0; return;",
    count=2)
# SIOCGIFCONF: struct (16, write) + the ifc_buf (cap, write)
rep("     if(!lx_range_ok(pr, f->rdx, 16)){ f->rax = (u64)-14; return; }",
    "     if(!lx_range_ok(pr, f->rdx, 16) || lx_buf_denied(pr, f->rdx, 16, true)){ f->rax = (u64)-14; return; }   " + D)
rep("      if(cap < 0 || (cap && !lx_range_ok(pr, (u64)bufp, (u64)cap))){ f->rax = (u64)-14; return; }",
    "      if(cap < 0 || (cap && !lx_range_ok(pr, (u64)bufp, (u64)cap)) || (cap && lx_buf_denied(pr, (u64)bufp, (u64)cap, true))){ f->rax = (u64)-14; return; }   " + D)
# SIOC* name-based ifreq (40, write)
rep("    if(!lx_range_ok(pr, f->rdx, 40)){ f->rax = (u64)-14; return; }",
    "    if(!lx_range_ok(pr, f->rdx, 40) || lx_buf_denied(pr, f->rdx, 40, true)){ f->rax = (u64)-14; return; }   " + D)
open(P, "w").write(s)
print("stage 1 written (ioctl TCGETS/TCSETS handled separately below)")
