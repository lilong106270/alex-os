/* specctrl_msr.c - s181 IA32_SPEC_CTRL claim. */
#include "specctrl_msr.h"
#ifndef LONGOS_SPECCTRL_MSR_HOST_TEST
#include "serial.h"
bool specctrl_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 7u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    u32 leaf7_edx = edx;
    if(!specctrl_msr_gate(leaf7_edx)) return false;
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(SPECCTRL_MSR_ID));
    u64 v = ((u64)hi << 32) | lo;
    serial_text("[SPECCTRL-MSR] v="); serial_hex64(v);
    serial_text(" ibrs="); serial_hex32(specctrl_msr_ibrs(v) ? 1u : 0u);
    serial_text(" ssbd="); serial_hex32(specctrl_msr_ssbd(v) ? 1u : 0u);
    bool ok = specctrl_msr_ok(max_leaf, leaf7_edx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
