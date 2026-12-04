#!/usr/bin/env python3
"""o172 :not() fix: inner selector slot collision.

Root cause: sel_parse_complex calls ss_parse_one with
ss == &comp->ss[comp->nss] (the slot reserved for the :not entry
itself). The PS_NOT branch stored the inner selector at
slot = comp->nss, overwriting the :not entry; the following
ss->op/ss->sub writes landed on the inner entry (kind stays
SS_CLS), and the caller's c->nss++ left a phantom third slot
(kind 0 -> ss_match false), so a compound containing :not()
never matched anything.

Fix: inner selector goes into the NEXT slot (comp->nss + 1);
sub = slot + 1 then points back at it via ss[sub - 1].
"""
import sys

P = "src/browser.c"
src = open(P).read()

old = """            if (comp->nss >= SEL_MAXSS - 1) return -1;
            int slot = comp->nss;
            comp->ss[slot] = in;"""
new = """            if (comp->nss >= SEL_MAXSS - 1) return -1;
            int slot = comp->nss + 1;   /* the inner selector lives in the slot AFTER the :not entry itself: in sel_parse_complex ss == &comp->ss[comp->nss], so slot == comp->nss would overwrite the :not entry with its own argument */
            comp->ss[slot] = in;"""
assert src.count(old) == 1, f"anchor count {src.count(old)}"
src = src.replace(old, new)
open(P, "w").write(src)
print("o172_notfix applied")
