#!/usr/bin/env python3
"""TEMPORARY o90 debug: log the ENOMEM sites Go's runtime treats as fatal
(its 0xF1 suicide marker) so the next o90 run names the failing syscall.
Revert after定罪: remove the four DBG prints, rebuild, re-verify."""
import sys
P = "src/process.c"
s = open(P).read()

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"anchor miss ({n} != {count}): {old[:110]!r}"
    s = s.replace(old, new)

rep("else { base = lx_va_alloc(pr, pages * 4096); if(!base){ f->rax = (u64)-12; return; } }",
    "else { base = lx_va_alloc(pr, pages * 4096); if(!base){ serial_text(\"[DBG-MAP-FAIL] va_alloc len=\"); serial_hex64(len); serial_text(\"\\r\\n\"); f->rax = (u64)-12; return; } }")
rep("if(pr->lx_nrsv >= 512){ f->rax = (u64)-12; return; }",
    "if(pr->lx_nrsv >= 512){ serial_text(\"[DBG-MAP-FAIL] rsv-full len=\"); serial_hex64(len); serial_text(\"\\r\\n\"); f->rax = (u64)-12; return; }")
rep("if(!cov){ f->rax = (u64)-12; return; }\n   }",
    "if(!cov){ serial_text(\"[DBG-MPROT-FAIL] addr=\"); serial_hex64(addr); serial_text(\" len=\"); serial_hex64(len); serial_text(\"\\r\\n\"); f->rax = (u64)-12; return; }\n   }")
rep("if(!any){ f->rax = (u64)-12; return; } }   /* o104:",
    "if(!any){ serial_text(\"[DBG-MUNMAP-FAIL] addr=\"); serial_hex64(ua); serial_text(\" len=\"); serial_hex64(ul); serial_text(\"\\r\\n\"); f->rax = (u64)-12; return; } }   /* o104:")

open(P, "w").write(s)
print("o90dbg written")
