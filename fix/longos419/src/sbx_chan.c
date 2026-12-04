/* sbx_chan.c -- sandbox IPC loopback transport (step 2).
 * Two byte-stream rings + leaf spinlocks. See sbx_chan.h for the
 * lock discipline. Single producer + single consumer per ring.
 */
#include "sbx_chan.h"
#include "sbx_lx_host.h"
#include "spinlock.h"
#include "sched.h"

#define SBX_CHAN_MASK (SBX_CHAN_SIZE - 1u)
#define SBX_CHAN_CHUNK 8192u /* max bytes copied per lock hold */

typedef struct {
    spinlock_t lock;
    u8 buf[SBX_CHAN_SIZE];
    volatile u32 head; /* write index */
    volatile u32 tail; /* read index */
} sbx_ring_t;

static sbx_ring_t ch_hr;
static sbx_ring_t ch_rh;

void sbx_chan_init(void) {
    u32 i;
    ch_hr.lock.v = 0; ch_hr.head = 0; ch_hr.tail = 0;
    ch_rh.lock.v = 0; ch_rh.head = 0; ch_rh.tail = 0;
    for (i = 0; i < SBX_CHAN_SIZE; i++) {
        ch_hr.buf[i] = 0;
        ch_rh.buf[i] = 0;
    }
}

/* Copy n bytes from src into the ring at index idx (wrap-aware).
 * Caller holds the ring lock and guarantees n bytes of free space. */
static void ring_put(sbx_ring_t *r, u32 idx, const u8 *src, u32 n) {
    u32 first = SBX_CHAN_SIZE - idx;
    u32 i;
    if (first > n) first = n;
    for (i = 0; i < first; i++) r->buf[idx + i] = src[i];
    for (i = first; i < n; i++) r->buf[i - first] = src[i];
}

/* Copy n bytes out of the ring at index idx (wrap-aware). */
static void ring_get(sbx_ring_t *r, u32 idx, u8 *dst, u32 n) {
    u32 first = SBX_CHAN_SIZE - idx;
    u32 i;
    if (first > n) first = n;
    for (i = 0; i < first; i++) dst[i] = r->buf[idx + i];
    for (i = first; i < n; i++) dst[i] = r->buf[i - first];
}

static void ring_send(sbx_ring_t *r, const u8 *data, u32 n) {
    u32 off = 0;
    while (off < n) {
        u64 f;
        u32 used, free, take;
        f = spin_lock(&r->lock);
        used = (r->head - r->tail) & SBX_CHAN_MASK;
        free = (SBX_CHAN_SIZE - 1u) - used;
        take = n - off;
        if (take > free) take = free;
        if (take > SBX_CHAN_CHUNK) take = SBX_CHAN_CHUNK;
        if (take) {
            ring_put(r, r->head, data + off, take);
            r->head = (r->head + take) & SBX_CHAN_MASK;
            off += take;
        }
        spin_unlock(&r->lock, f);
        if (!take) thread_sleep_ticks(1);
    }
}

static u32 ring_recv(sbx_ring_t *r, u8 *out, u32 max) {
    u64 f;
    u32 used, take;
    f = spin_lock(&r->lock);
    used = (r->head - r->tail) & SBX_CHAN_MASK;
    take = used < max ? used : max;
    if (take > SBX_CHAN_CHUNK) take = SBX_CHAN_CHUNK;
    if (take) {
        ring_get(r, r->tail, out, take);
        r->tail = (r->tail + take) & SBX_CHAN_MASK;
    }
    spin_unlock(&r->lock, f);
    return take;
}

void sbx_chan_send_hr(const u8 *data, u32 n) {
    if (sbx_lx_mode()) { sbx_lx_send_hr(data, n); return; }
    ring_send(&ch_hr, data, n);
}
void sbx_chan_send_rh(const u8 *data, u32 n) { ring_send(&ch_rh, data, n); }
u32 sbx_chan_recv_hr(u8 *out, u32 max) { return ring_recv(&ch_hr, out, max); }
u32 sbx_chan_recv_rh(u8 *out, u32 max) {
    if (sbx_lx_mode()) return sbx_lx_recv_rh(out, max);
    return ring_recv(&ch_rh, out, max);
}
