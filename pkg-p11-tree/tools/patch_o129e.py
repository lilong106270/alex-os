#!/usr/bin/env python3
"""o129 stage 2d: address-pointer holes found by probe164 run 2:
- recvfrom on EP_UNIX (socketpair) ignores addr entirely (ret=2, data consumed);
- recvmsg's msg_name write is a condition-skip (silent success on a bad pointer);
- sendmsg/sendto to AF_UNIX sockets read the destination via ux_parse_addr,
  which range-checks but never denied-checks -> direct read of a PROT_NONE page.
All four now return EFAULT before touching the queue."""
import sys

P = "src/process.c"
lines = open(P).read().split("\n")

D = "/* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */"

def find(needle, start=0):
    for i in range(start, len(lines)):
        if needle in lines[i]:
            return i
    raise AssertionError(f"not found: {needle!r}")

def case_start(label, start=0):
    return find(f"  case {label}:", start)

def insert_after(idx, text):
    lines.insert(idx + 1, text)

# 1. recvfrom EP_UNIX: guard addr/addrlen before the queue read.
i = find("recvfrom(fd, buf, len, flags=r10")
j = find("if(pr->ep[fd].kind == EP_UNIX){", i)
k = find("ep_t* ue = &pr->ep[fd];", j)
assert "o91" in lines[j]
insert_after(k, f"   if(f->r8 && f->r9 && (!lx_range_ok(pr, f->r8, 110) || !lx_range_ok(pr, f->r9, 4) || lx_buf_denied(pr, f->r8, 110, true) || lx_buf_denied(pr, f->r9, 4, true))){{ f->rax = (u64)-14; return; }}   {D}")

# 2. recvmsg (case 47): guard msg_name before any branch uses it.
i = find("recvmsg(fd, msghdr, flags)")
j = find("u64 nameva = mh[0]; u32 namelen = (u32)mh[1];", i)
insert_after(j, f"   if(nameva && namelen && (!lx_range_ok(pr, nameva, namelen) || lx_buf_denied(pr, nameva, namelen, true))){{ f->rax = (u64)-14; return; }}   {D}")

# 3. sendmsg (case 46): guard the destination address before ux_parse_addr.
i = find("sendmsg(fd, msghdr, flags)")
j = find("u64 nameva = mh[0]; u32 namelen = (u32)mh[1];", i)
insert_after(j, f"   if(nameva && (!lx_range_ok(pr, nameva, namelen) || lx_buf_denied(pr, nameva, namelen, false))){{ f->rax = (u64)-14; return; }}   {D}")

# 4. sendto (case 44) UX branch: guard the destination before ux_parse_addr.
i = find("sendto(fd, buf, len, flags=r10")
j = find("if(!ux_parse_addr(pr, f->r8, f->r9, gpath))", i)
assert j < find("recvfrom(fd, buf, len, flags=r10", i)
lines.insert(j, f"    if(f->r8 && (!lx_range_ok(pr, f->r8, f->r9) || lx_buf_denied(pr, f->r8, f->r9, false))){{ f->rax = (u64)-14; return; }}   {D}")

open(P, "w").write("\n".join(lines))
print("stage 2d written")
