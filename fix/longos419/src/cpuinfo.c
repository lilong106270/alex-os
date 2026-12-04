#include "cpuinfo.h"
#include "serial.h"
#include <cpuid.h>

static char brand[49];
static char feats[160];
static char vendor[13];
static u32 f_family, f_model, f_stepping, f_phys_bits, f_virt_bits;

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

    /* vendor string: leaf 0 gives EBX, EDX, ECX in that order */
    {
        unsigned int v[3];
        __cpuid(0, eax, v[0], v[2], v[1]);
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 4; j++)
                vendor[i * 4 + j] = (char)(v[i] >> (j * 8));
        vendor[12] = 0;
    }

    unsigned int e1x = 0, e1d = 0, e7b = 0, ex1d = 0;
    if (__get_cpuid_max(0, 0) >= 1) {
        __cpuid(1, eax, ebx, e1x, e1d);
        u32 fb = (eax >> 8) & 0xf, mb = (eax >> 4) & 0xf;
        f_family = fb + ((fb == 0xf) ? ((eax >> 20) & 0xff) : 0);
        f_model = mb + ((fb == 6 || fb == 0xf) ? (((eax >> 16) & 0xf) << 4) : 0);
        f_stepping = eax & 0xf;
    }
    /* address widths: CPUID 0x80000008 EAX[7:0]=physical, [15:8]=virtual.
       Probed for real (the spare-host KVM hang was a hardcoded PCI
       window sized from the dev machine's width); leaf absent -> 0. */
    if (maxext >= 0x80000008) {
        __cpuid(0x80000008, eax, ebx, ecx, edx);
        f_phys_bits = eax & 0xff;
        f_virt_bits = (eax >> 8) & 0xff;
    }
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
const char *cpu_vendor(void) { return vendor; }
u32 cpu_family(void) { return f_family; }
u32 cpu_model(void) { return f_model; }
u32 cpu_stepping(void) { return f_stepping; }
u32 cpu_phys_bits(void) { return f_phys_bits; }
u32 cpu_virt_bits(void) { return f_virt_bits; }
