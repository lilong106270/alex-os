#!/usr/bin/env python3
"""o172: remove the [O172DBG] :not diagnostic print (root cause fixed
in tmp/o172_notfix.py; mechanism verified live in run10)."""
P = "src/browser.c"
src = open(P).read()

old = """        case PS_NOT: { bool r = ss->sub > 0 && !ss_match(&comp->ss[ss->sub - 1], c, comp);
            if (c->cls[0] == 'x') { serial_text("[O172DBG] not tag="); serial_text(c->tag); serial_text(" cls="); serial_text(c->cls); serial_text(" sub="); serial_hex32((u32)ss->sub); serial_text(" inkind="); serial_hex32((u32)comp->ss[ss->sub - 1].kind); serial_text(" inname="); serial_text(comp->ss[ss->sub - 1].name); serial_text(" inmatch="); serial_hex32((u32)ss_match(&comp->ss[ss->sub - 1], c, comp)); serial_text(" r="); serial_hex32((u32)r); serial_text("\\r\\n"); }
            return r; }"""
new = """        case PS_NOT: return ss->sub > 0 && !ss_match(&comp->ss[ss->sub - 1], c, comp);"""
assert src.count(old) == 1, f"anchor count {src.count(old)}"
src = src.replace(old, new)
open(P, "w").write(src)
print("o172_dbgclean applied")
