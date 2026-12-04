#!/usr/bin/env python3
"""o133: extend the o128 PROT_NONE marker encoding to file- and memfd-backed
fresh mmaps (the residual o128 itself named).
Why: a fresh PROT_NONE file/memfd page was mapped present+U+read-only, so
the guest itself could READ it (protection violation) and lx_buf_denied
blessed reads (present PTE + U bit, no marker, no reservation) -- so the
o129 syscall guards did not EFAULT on such buffers either.
Fix (mirror o128, same flip: clear present/W, set PTE bit9, keep the frame,
invlpg; mprotect's restore path already understands the marker):
- main eager loop: drop the !me && !mm exclusion (binder stays excluded:
  its receive buffer is kernel-accessed, out of scope);
- memfd MAP_SHARED early-return loop: same flip inside its loop.
Untouched: large-anon lazy reservations (rsv_prot=0 already denies),
mprotect-to-NONE (already marker), binder mmap.
Known follow-up (same for anon markers since o128, not fixed here):
munmap skips non-present PTEs (proc_va_ptr returns NULL), so a marker
page's frame is only reclaimed at process exit, not at munmap."""
import sys

P = "src/process.c"
s = open(P).read()

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"anchor miss ({n} != {count}): {old[:110]!r}"
    s = s.replace(old, new)

# memfd MAP_SHARED early loop: flip PROT_NONE pages to the marker encoding.
rep("""    for(u64 i = 0; i < pages; i++){
     u64 idx = f->r9 / 4096 + i;
     u64 phys = idx < mm->nframes ? mm->frames[idx] : mfd_zpage;
     if(!phys || !map_user_prot(pr, base + i * 4096, phys, (f->rdx & 2) != 0)){ f->rax = (u64)-12; return; }
    }""",
    """    for(u64 i = 0; i < pages; i++){
     u64 idx = f->r9 / 4096 + i;
     u64 phys = idx < mm->nframes ? mm->frames[idx] : mfd_zpage;
     if(!phys || !map_user_prot(pr, base + i * 4096, phys, (f->rdx & 2) != 0)){ f->rax = (u64)-12; return; }
     if(!(f->rdx & 7)){   /* o133: memfd-SHARED PROT_NONE also born in the marker encoding (frame retained for mprotect restore, same as the main loop) */
      u64* pte = lx_pte_of(pr, base + i * 4096);
      if(pte && (*pte & 1ULL)){ *pte = (*pte & ~1ULL & ~2ULL) | 0x200ULL; __asm__ volatile("invlpg (%0)"::"r"(base + i * 4096):"memory"); }
     }
    }""")

# Main eager loop: extend the o128 flip to file- and memfd-backed pages.
rep("""    if(!(f->rdx & 7) && !me && !mm && !bmap){   /* o128: a fresh PROT_NONE anonymous page must be born in the marker encoding (non-present + bit 9, frame retained) - mapping it present+U+RO made it readable by the guest AND by kernel copy-in (probe159: user read succeeded, fcntl13 read a zero flock). mprotect's restore path already understands the marker. File/memfd PROT_NONE keeps the old encoding for now (residual, same family). */""",
    """    if(!(f->rdx & 7) && !bmap){   /* o128: a fresh PROT_NONE page must be born in the marker encoding (non-present + bit 9, frame retained) - mapping it present+U+RO made it readable by the guest AND by kernel copy-in (probe159: user read succeeded, fcntl13 read a zero flock). mprotect's restore path already understands the marker. o133: extended from anonymous-only to file- and memfd-backed pages (binder stays excluded: its receive buffer is kernel-accessed). */""")

open(P, "w").write(s)
print("o133 written")
