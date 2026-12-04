/* sbx_chan.h -- sandbox IPC loopback transport (step 2).
 *
 * Two byte-stream rings (host->renderer, renderer->host), each 64 KiB,
 * spinlock-guarded. Stream semantics are deliberately identical to a
 * socketpair: the codec (sbx_ipc.h) frames on top, so step 3 swaps
 * this file for a real socketpair without touching the protocol.
 *
 * Lock discipline: each ring has its own leaf spinlock, taken alone
 * (never nested under sched/heap/pmm locks) and only for a bounded
 * copy (<= 8 KiB per hold). send() never sleeps while holding the
 * lock: it copies what fits, drops the lock, sleeps 1 tick, retries.
 * recv() is non-blocking (0 = empty).
 */
#ifndef SBX_CHAN_H
#define SBX_CHAN_H
#include "types.h"

#define SBX_CHAN_SIZE 65536u

void sbx_chan_init(void);
/* Blocking send (sleeps 1 tick when the ring is full). */
void sbx_chan_send_hr(const u8 *data, u32 n);
void sbx_chan_send_rh(const u8 *data, u32 n);
/* Non-blocking drain. Returns bytes copied (0 = empty). */
u32 sbx_chan_recv_hr(u8 *out, u32 max);
u32 sbx_chan_recv_rh(u8 *out, u32 max);

#endif /* SBX_CHAN_H */
