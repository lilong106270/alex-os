#include "klog.h"
#define KLOG_SIZE 32768u
static char klog_ring[KLOG_SIZE];
static u64 klog_written;
void klog_putc(char c) {
    klog_ring[klog_written % KLOG_SIZE] = c;
    klog_written++;
}
u64 klog_total(void) { return klog_written; }
u32 klog_snapshot(char *buf, u32 cap) {
    if (cap == 0) return 0;
    u64 avail = klog_written < KLOG_SIZE ? klog_written : KLOG_SIZE;
    u32 n = avail < cap - 1 ? (u32)avail : cap - 1;
    u64 start = klog_written - n;
    for (u32 i = 0; i < n; i++) buf[i] = klog_ring[(start + i) % KLOG_SIZE];
    buf[n] = 0;
    return n;
}
