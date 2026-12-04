#!/usr/bin/env python3
"""TEMPORARY o90 debug stage 3: for sigaltstack oss, print the covering
rsv entry (va/len/prot), the PTE, and lx_nrsv, to confirm the stale-rsv
hypothesis: mprotect split fails when the 512-slot rsv table is full,
so rsv_prot stays 0 while the PTE is RW, and o129's lx_buf_denied
(rsv-first) then EFAULTs a live stack buffer. Revert after定罪."""
import sys
P = "src/process.c"
s = open(P).read()

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"anchor miss ({n} != {count}): {old[:110]!r}"
    s = s.replace(old, new)

rep("""   { serial_text("[DBG-ALT] ss="); serial_hex64(f->rdi);""",
"""   if(f->rsi){ u64 opg = f->rsi & ~0xFFFULL; u64* opte = lx_pte_of(pr, opg); int rp = -1; u64 rva = 0, rlen = 0; for(int i = 0; i < pr->lx_nrsv; i++) if(opg >= pr->lx_rsv_va[i] && opg < pr->lx_rsv_va[i] + pr->lx_rsv_len[i]){ rp = pr->lx_rsv_prot[i]; rva = pr->lx_rsv_va[i]; rlen = pr->lx_rsv_len[i]; break; } serial_text("[DBG-ALT-RSV] nrsv="); serial_hex32((u32)pr->lx_nrsv); serial_text(" rsvprot="); serial_hex32((u32)rp); serial_text(" rsvva="); serial_hex64(rva); serial_text(" rsvlen="); serial_hex64(rlen); serial_text(" pte="); serial_hex64(opte ? *opte : 0); serial_text("\\r\\n"); }
   { serial_text("[DBG-ALT] ss="); serial_hex64(f->rdi);""")

open(P, "w").write(s)
print("o90dbg3 written")
