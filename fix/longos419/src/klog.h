#ifndef KLOG_H
#define KLOG_H
#include "types.h"
/* O27: kernel log (dmesg) ring buffer. serial_putc tees every byte
   here from the very first moments (plain statics, no init, no locks:
   a lost byte under an IRQ race is acceptable for a log viewer).
   The buffer holds the last 32 KiB of kernel serial output. */
void klog_putc(char c);
u64 klog_total(void);                 /* bytes ever written */
/* Copy the last min(cap, available) bytes into buf (NUL-terminated,
   may start mid-line). Returns the byte count copied. */
u32 klog_snapshot(char *buf, u32 cap);
#endif
