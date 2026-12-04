#ifndef CPUINFO_H
#define CPUINFO_H
#include "types.h"
/* O27: CPU identification (CPUID): brand string + feature checklist.
   Displayed in System Monitor / About and logged at boot. */
void cpuinfo_init(void);
const char *cpu_brand(void);
/* Space-separated list of present features from the checklist
   (sse sse2 sse3 ssse3 sse4.1 sse4.2 popcnt aes avx avx2 avx512f
   x2apic hypervisor nx lm smep smap), "" if none. Static buffer. */
const char *cpu_features(void);
#endif
