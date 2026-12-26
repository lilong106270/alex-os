/* mcgctl_msr.c - s184 IA32_MCG_CTL claim. */
#include "mcgctl_msr.h"
#ifndef LONGOS_MCGCTL_MSR_HOST_TEST
#include "serial.h"
bool mcgctl_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!mcgctl_msr_gate(leaf1_edx)) return false;
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(MCGCTL_MSR_ID));
    u64 v = ((u64)hi << 32) | lo;
    serial_text("[MCGCTL-MSR] v="); serial_hex64(v);
    serial_text(" bit0="); serial_hex32(mcgctl_msr_bit0(v) ? 1u : 0u);
    bool ok = mcgctl_msr_ok(max_leaf, leaf1_edx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
