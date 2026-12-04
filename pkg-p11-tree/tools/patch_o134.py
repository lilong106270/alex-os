#!/usr/bin/env python3
"""o134: SIGSEGV/async delivery slot leak (o133 probe168 first version:
8 faults in one process, 5th delivery refused, process killed).
Root cause: a handler that escapes via siglongjmp (or swapcontext)
never runs rt_sigreturn, so its sigstk slot is never popped; the
4-slot array then fills and every later delivery is refused (fault
path: kill; async path: pending silently dropped).
Fix, both prongs:
- Stack-discipline unwind at delivery time: while the top slot's
  frame sits BELOW the thread's current rsp, the handler has been
  left without rt_sigreturn, so pop it. Genuine nesting keeps rsp
  below the frame, so it never pops a live handler. Only main-stack
  frames qualify (frame sp within 1 KiB below the saved interrupted
  rsp); altstack frames have incomparable addresses and are left
  alone (conservative: an altstack slot on top stops the unwind,
  preserving any live main-stack slot beneath it).
- Depth 4 -> 16 for genuine deep nesting (array + both caps).
Both delivery sites (fault_dispatch SIGSEGV, lx_dispatch async)
get the unwind; rt_sigreturn is unchanged (it pops exactly one
live slot)."""
import sys

P = "src/process.c"
s = open(P).read()

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"anchor miss ({n} != {count}): {old[:110]!r}"
    s = s.replace(old, new)

rep(" u64 sigmask; u64 sigpend_t; frame sigstk[4]; u64 sigstk_mask[4]; u64 sigstk_sp[4]; int sigsp;",
    " u64 sigmask; u64 sigpend_t; frame sigstk[LX_SIGDEPTH]; u64 sigstk_mask[LX_SIGDEPTH]; u64 sigstk_sp[LX_SIGDEPTH]; int sigsp;")

rep("""typedef struct { bool used; int tid; proc_t* pr; u64 ctid; u64 fs; void* kstack;""",
    """#define LX_SIGDEPTH 16   /* o134: handler nesting depth (was 4; the unwind below reclaims abandoned slots, this covers genuine deep nesting) */
typedef struct { bool used; int tid; proc_t* pr; u64 ctid; u64 fs; void* kstack;""")

rep("""void fault_dispatch(frame* f){""",
    """/* o134: drop handler slots abandoned without rt_sigreturn (siglongjmp /
   swapcontext escape). A live handler's stack stays at or below its
   frame; once the thread's rsp has risen back above the frame, that
   handler is gone and its slot is stale. Main-stack frames only. */
static void lx_sig_unwind_stale(lxthr_t* t, u64 cur_rsp){
 while(t->sigsp > 0){
  int i = t->sigsp - 1;
  u64 saved_rsp = t->sigstk[i].rsp;
  u64 sp = t->sigstk_sp[i];
  if(saved_rsp < sp || saved_rsp - sp > 1024) break;   /* altstack frame: addresses incomparable, stop */
  if(cur_rsp <= sp) break;                              /* still inside the handler subtree */
  t->sigsp--;
 }
}

void fault_dispatch(frame* f){""")

rep("""  u64 h = pr->lx_sighand[11]; u64 restorer = pr->lx_sigact_restorer[11];
  lxthr_t* flt = lx_cur_thr();
  if(h > 1 && restorer && flt && flt->sigsp < 4){""",
    """  u64 h = pr->lx_sighand[11]; u64 restorer = pr->lx_sigact_restorer[11];
  lxthr_t* flt = lx_cur_thr();
  if(flt) lx_sig_unwind_stale(flt, f->rsp);   /* o134: reclaim slots abandoned via longjmp */
  if(h > 1 && restorer && flt && flt->sigsp < LX_SIGDEPTH){""")

rep(""" lxthr_t* dlt = lx_cur_thr();
 if(!dlt) goto susp_done;   /* no thread slot (should not happen for lx threads): leave pending */""",
    """ lxthr_t* dlt = lx_cur_thr();
 if(!dlt) goto susp_done;   /* no thread slot (should not happen for lx threads): leave pending */
 lx_sig_unwind_stale(dlt, f->rsp);   /* o134: same abandoned-slot reclaim as the fault path (also keeps the SIGURG nesting rule honest) */""")

rep("  if(dlt->sigsp >= 4){ lx_pend_clear(pr, dlt, bit); goto susp_done; }",
    "  if(dlt->sigsp >= LX_SIGDEPTH){ lx_pend_clear(pr, dlt, bit); goto susp_done; }")

open(P, "w").write(s)
print("o134 written")
