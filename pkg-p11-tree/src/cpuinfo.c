#include "cpuinfo.h"
#include "serial.h"
#include <cpuid.h>

static char brand[49];
static char feats[160];

static u32 append(char *buf, u32 n, const char *s) { while (*s) buf[n++] = *s++; buf[n] = 0; return n; }

void cpuinfo_init(void) {
    unsigned int eax, ebx, ecx, edx;
    /* brand string: leaves 0x80000002..4 */
    unsigned int maxext = __get_cpuid_max(0x80000000, 0);
    if (maxext >= 0x80000004) {
        unsigned int *p = (unsigned int *)brand;
        for (unsigned int i = 0; i < 3; i++) {
            __cpuid(0x80000002 + i, p[i * 4], p[i * 4 + 1], p[i * 4 + 2], p[i * 4 + 3]);
        }
        brand[48] = 0;
    } else {
        append(brand, 0, "unknown CPU");
    }
    /* trim leading spaces */
    u32 off = 0; while (brand[off] == ' ') off++;
    if (off) { u32 i = 0; while (brand[off + i]) { brand[i] = brand[off + i]; i++; } brand[i] = 0; }

    unsigned int e1x = 0, e1d = 0, e7b = 0, ex1d = 0;
    if (__get_cpuid_max(0, 0) >= 1) __cpuid(1, eax, ebx, e1x, e1d);
    if (__get_cpuid_max(0, 0) >= 7) __cpuid_count(7, 0, eax, e7b, ecx, edx);
    if (maxext >= 0x80000001) __cpuid(0x80000001, eax, ebx, ecx, ex1d);

    u32 n = 0;
    struct { unsigned int reg; unsigned int bit; const char *name; } tab[] = {
        { e1d, 25, "sse" }, { e1d, 26, "sse2" }, { e1x, 0, "sse3" }, { e1x, 9, "ssse3" },
        { e1x, 19, "sse4.1" }, { e1x, 20, "sse4.2" }, { e1x, 23, "popcnt" }, { e1x, 25, "aes" },
        { e1x, 28, "avx" }, { e7b, 5, "avx2" }, { e7b, 16, "avx512f" }, { e1x, 21, "x2apic" },
        { e1x, 31, "hypervisor" }, { ex1d, 20, "nx" }, { ex1d, 29, "lm" },
        { e7b, 7, "smep" }, { e7b, 20, "smap" },
    };
    for (u32 i = 0; i < sizeof(tab) / sizeof(tab[0]); i++) {
        if (tab[i].reg & (1u << tab[i].bit)) {
            if (n) feats[n++] = ' ';
            n = append(feats, n, tab[i].name);
        }
    }
    feats[n] = 0;
    serial_text("[CPU] "); serial_text(brand); serial_text("\r\n");
    serial_text("[CPU] features: "); serial_text(feats[0] ? feats : "(none)"); serial_text("\r\n");
}
const char *cpu_brand(void) { return brand; }
const char *cpu_features(void) { return feats; }
