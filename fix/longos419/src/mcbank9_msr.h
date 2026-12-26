#ifndef LONGOS_MCBANK9_MSR_H
#define LONGOS_MCBANK9_MSR_H
#include "types.h"
/* s196 IA32_MC9_CTL/STATUS claim: MSR 0x424/0x425, gated by
   CPUID leaf1 EDX MCA bit14 (s186 mcbank covered MC0 0x400/0x401,
   s188 mcbank1 MC1 0x404/0x405, s189 mcbank2 MC2 0x408/0x409, s190 mcbank3 MC3 0x40C/0x40D, s191 mcbank4 MC4 0x410/0x411, s192 mcbank5 MC5 0x414/0x415, s193 mcbank6 MC6 0x418/0x419, s194 mcbank7 MC7 0x41C/0x41D, s195 mcbank8 MC8 0x420/0x421; MCG_CAP count=0A so this is the last). Read-only rdmsr. */
#define MCBANK9_CTL_MSR_ID 0x424u
#define MCBANK9_STATUS_MSR_ID 0x425u
static inline bool mcbank9_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcbank9_msr_valid(u64 status){ return (u32)(status >> 63); }
static inline bool mcbank9_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 ctl, u64 status){
    (void)ctl; (void)status;
    return max_leaf >= 1u && mcbank9_msr_gate(leaf1_edx);
}
bool mcbank9_msr_init(void);
#endif
