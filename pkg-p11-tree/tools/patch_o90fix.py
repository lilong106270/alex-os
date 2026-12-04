#!/usr/bin/env python3
"""o90 fix + debug revert.
Root cause (third debug round, serial evidence): Go 1.22 mmaps its heap
arena as a 64MB PROT_NONE lazy reservation (rsv prot 0), then makes the
first 4MB RW with MAP_FIXED mmap. Our mmap never retired the overlapped
reservation, so the 64MB prot-0 entry kept covering the live RW pages;
o129's lx_buf_denied checks the reservation FIRST and EFAULTed Go's
sigaltstack oss buffer (a stack_t on a g0 stack in that range), and Go's
raw sigaltstack wrapper suicides to 0xF1 on any error. Stage-1 DBG had
already excluded mmap/mprotect/munmap ENOMEM.
Fix: in mmap, split the reservation at both edges of the new mapping and
drop fully-covered entries before installing it (same split-then-remove
discipline mprotect/munmap already use). Also reverts all temporary
DBG prints from patch_o90dbg*.py."""
import sys
P = "src/process.c"
s = open(P).read()

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"anchor miss ({n} != {count}): {old[:110]!r}"
    s = s.replace(old, new)

# --- revert debug prints (stage 1) ---
rep(r"""else { base = lx_va_alloc(pr, pages * 4096); if(!base){ serial_text("[DBG-MAP-FAIL] va_alloc len="); serial_hex64(len); serial_text("\r\n"); f->rax = (u64)-12; return; } }""",
    r"""else { base = lx_va_alloc(pr, pages * 4096); if(!base){ f->rax = (u64)-12; return; } }""")
rep(r"""if(pr->lx_nrsv >= 512){ serial_text("[DBG-MAP-FAIL] rsv-full len="); serial_hex64(len); serial_text("\r\n"); f->rax = (u64)-12; return; }""",
    r"""if(pr->lx_nrsv >= 512){ f->rax = (u64)-12; return; }""")
rep(r"""if(!cov){ serial_text("[DBG-MPROT-FAIL] addr="); serial_hex64(addr); serial_text(" len="); serial_hex64(len); serial_text("\r\n"); f->rax = (u64)-12; return; }
   }""",
    r"""if(!cov){ f->rax = (u64)-12; return; }
   }""")
rep(r"""if(!any){ serial_text("[DBG-MUNMAP-FAIL] addr="); serial_hex64(ua); serial_text(" len="); serial_hex64(ul); serial_text("\r\n"); f->rax = (u64)-12; return; } }   /* o104:""",
    r"""if(!any){ f->rax = (u64)-12; return; } }   /* o104:""")

# --- revert debug prints (stage 2, sigaltstack) ---
rep(r"""if(f->rsi){ if(!lx_range_ok(pr, f->rsi, 24) || lx_buf_denied(pr, f->rsi, 24, true)){ serial_text("[DBG-ALT-FAIL] oss\r\n"); f->rax = (u64)-14; return; }""",
    r"""if(f->rsi){ if(!lx_range_ok(pr, f->rsi, 24) || lx_buf_denied(pr, f->rsi, 24, true)){ f->rax = (u64)-14; return; }""")
rep(r"""if(f->rdi){ if(!lx_range_ok(pr, f->rdi, 24) || lx_buf_denied(pr, f->rdi, 24, false)){ serial_text("[DBG-ALT-FAIL] ss\r\n"); f->rax = (u64)-14; return; }""",
    r"""if(f->rdi){ if(!lx_range_ok(pr, f->rdi, 24) || lx_buf_denied(pr, f->rdi, 24, false)){ f->rax = (u64)-14; return; }""")

# --- the fix: retire overlapped reservations in mmap ---
rep(r"""   if(!lx_range_ok(pr, base, pages * 4096)){ f->rax = (u64)-12; return; }""",
    r"""   if(!lx_range_ok(pr, base, pages * 4096)){ f->rax = (u64)-12; return; }
   { u64 _fx0 = base, _fx1 = base + pages * 4096; lx_rsv_split(pr, _fx0); lx_rsv_split(pr, _fx1); for(int i = 0; i < pr->lx_nrsv;){ u64 va = pr->lx_rsv_va[i], vl = pr->lx_rsv_len[i]; if(va >= _fx0 && va + vl <= _fx1){ pr->lx_nrsv--; pr->lx_rsv_va[i] = pr->lx_rsv_va[pr->lx_nrsv]; pr->lx_rsv_len[i] = pr->lx_rsv_len[pr->lx_nrsv]; pr->lx_rsv_prot[i] = pr->lx_rsv_prot[pr->lx_nrsv]; continue; } i++; } }   /* o90fix: retire reservations overlapped by the new mapping (MAP_FIXED over a PROT_NONE arena reservation left a stale prot-0 entry covering live RW pages, and lx_buf_denied denied them; Go sigaltstack then EFAULTed and suicided to 0xF1). Split at both edges first, as mprotect does. */""")

open(P, "w").write(s)
print("o90fix written (debug prints still present: check DBG-ALT lines separately)")
