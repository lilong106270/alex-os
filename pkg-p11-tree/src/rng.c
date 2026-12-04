/* O33: RNG — see rng.h. */
#include "rng.h"
#include "sched.h"
#include "virtio_rng.h"

extern void rtc_read(int *year, int *mon, int *day, int *hour, int *min, int *sec);

static int rdrand_state = -1;   /* -1 unknown, 0 no, 1 yes */

static bool cpu_has_rdrand(void) {
    u32 ecx;
    __asm__ volatile("movl $1, %%eax; cpuid" : "=c"(ecx) : : "eax", "ebx", "edx");
    return (ecx >> 30) & 1;
}

bool rng_have_rdrand(void) {
    if (rdrand_state < 0) rdrand_state = cpu_has_rdrand() ? 1 : 0;
    return rdrand_state == 1;
}

static bool rdrand64(u64 *v) {
    for (int i = 0; i < 10; i++) {
        u8 ok;
        __asm__ volatile("rdrand %0; setc %1" : "=r"(*v), "=q"(ok) : : "cc");
        if (ok) return true;
    }
    return false;
}

static u64 xs_state;
static bool xs_seeded;

static u64 xorshift64star(void) {
    u64 x = xs_state;
    x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
    xs_state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

static void xs_seed(void) {
    int y, mo, d, h, mi, s;
    rtc_read(&y, &mo, &d, &h, &mi, &s);
    u64 t = ((u64)(u32)y << 40) ^ ((u64)(u32)mo << 32) ^ ((u64)(u32)d << 24) ^
            ((u64)(u32)h << 16) ^ ((u64)(u32)mi << 8) ^ (u64)(u32)s;
    xs_state = t ^ (sched_ticks_count() * 0x9E3779B97F4A7C15ULL) ^ 0xA0761D6478BD642FULL;
    if (!xs_state) xs_state = 0x123456789ABCDEFULL;
    /* churn the state so the seed structure is not visible in output */
    for (int i = 0; i < 16; i++) (void)xorshift64star();
    xs_seeded = true;
}

void rng_bytes(u8 *out, u32 n) {
    if (virtio_rng_present()) {
        int got = virtio_rng_read(out, n);
        if (got >= (int)n) return;
        out += got; n -= (u32)got;   /* top up from the chain below */
    }
    if (rng_have_rdrand()) {
        u32 i = 0;
        while (i < n) {
            u64 v;
            if (!rdrand64(&v)) break;   /* fall through to fallback for the rest */
            for (int k = 0; k < 8 && i < n; k++) out[i++] = (u8)(v >> (k * 8));
        }
        if (i >= n) return;
        /* partial: fill the tail with the fallback */
        u32 done = i;
        if (!xs_seeded) xs_seed();
        while (done < n) {
            u64 v = xorshift64star();
            for (int k = 0; k < 8 && done < n; k++) out[done++] = (u8)(v >> (k * 8));
        }
        return;
    }
    if (!xs_seeded) xs_seed();
    u32 i = 0;
    while (i < n) {
        u64 v = xorshift64star();
        for (int k = 0; k < 8 && i < n; k++) out[i++] = (u8)(v >> (k * 8));
    }
}
