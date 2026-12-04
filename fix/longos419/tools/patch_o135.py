#!/usr/bin/env python3
"""o135: munmap must reclaim marker-encoded PROT_NONE pages (o133
follow-up #2, the last named leftover from o128).
Root cause: munmap's frame loop translates via proc_va_ptr, which
returns NULL for a non-present PTE, so a marker page (non-present +
bit9, frame retained) was skipped entirely: the PTE stayed stale and
the frame stayed registered until process exit. A stale marker PTE
also made a second munmap of the same range wrongly succeed (the
coverage check counts bit9 as coverage) and re-ran lx_va_free on an
already-freed range.
Fix: in the frame loop, handle marker PTEs first, mirroring the
existing present-page branch line for line -- registered frame:
unmap + free + registry removal; memfd-shared range (frame belongs
to the slot): unmap only, never free. lx_pte_of is a pure walk (no
allocation), so calling it per page is safe.
Untouched: live marker pages (mprotect restore path), the o134
unwind + LX_SIGDEPTH 16, fork (which already skips non-present
entries, so no marker frame is ever shared with a child -- no
double-free risk from this reclaim)."""
import sys

P = "src/process.c"
s = open(P).read()

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"anchor miss ({n} != {count}): {old[:110]!r}"
    s = s.replace(old, new)

rep("""   for(u64 pg = ua; pg < ua + ul; pg += 4096){
    u8* ptr = proc_va_ptr(pr, pg);
    if(!ptr) continue;""",
    """   for(u64 pg = ua; pg < ua + ul; pg += 4096){
    { u64* mp = lx_pte_of(pr, pg);   /* o135: marker-encoded PROT_NONE pages are non-present, so proc_va_ptr below skips them and their frames leaked until exit (and the stale PTE made a second munmap wrongly succeed). Reclaim here, mirroring the present-page branch. */
      if(mp && (*mp & 0x200ULL) && !(*mp & 1ULL)){
       u64 phys = *mp & ~0xFFFULL;
       bool found = false;
       for(u32 i = 0; i < pr->nframes; i++) if(pr->frames[i] == phys){ pr->nframes--; pr->frames[i] = pr->frames[pr->nframes]; found = true; break; }
       if(found){ lx_unmap_page(pr, pg); pmm_free_frames(phys, 1); pr->fr_freed++; __asm__ volatile("invlpg (%0)"::"r"(pg):"memory"); }
       else { bool inshr = false; for(int i = 0; i < pr->lx_nmshm; i++) if(pg >= pr->lx_mshm_va[i] && pg < pr->lx_mshm_len[i]){ inshr = true; break; } if(inshr){ lx_unmap_page(pr, pg); __asm__ volatile("invlpg (%0)"::"r"(pg):"memory"); } }   /* memfd-shared frame belongs to the slot: unmap only, never free */
       continue;
      } }
    u8* ptr = proc_va_ptr(pr, pg);
    if(!ptr) continue;""")

open(P, "w").write(s)
print("o135 written")
