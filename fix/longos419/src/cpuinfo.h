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
/* Hardware inventory (2026-11-22): vendor string (CPUID leaf 0),
   family/model/stepping decoded from leaf 1, and the physical /
   virtual address widths probed from CPUID 0x80000008 - really
   probed, never hardcoded; 0 means the leaf is absent (reported
   as "na" by consumers, not silently defaulted). */
const char *cpu_vendor(void);
u32 cpu_family(void);
u32 cpu_model(void);
u32 cpu_stepping(void);
u32 cpu_phys_bits(void);
u32 cpu_virt_bits(void);
#endif
