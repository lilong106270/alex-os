/* fixedctr_msr.c - s188 IA32_FIXED_CTR0/1 claim. */
#include "fixedctr_msr.h"
#ifndef LONGOS_FIXEDCTR_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool fixedctr_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 0x0Au) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x0Au), "c"(0u));
    u32 leaf0a_eax = eax, leaf0a_edx = edx;
    if(!fixedctr_msr_gate(leaf0a_eax, leaf0a_edx)) return false;
    u64 ctr0 = rdmsr64(FIXEDCTR_CTR0_MSR_ID);
    u64 ctr1 = rdmsr64(FIXEDCTR_CTR1_MSR_ID);
    serial_text("[FIXEDCTR-MSR] ctr0="); serial_hex64(ctr0);
    serial_text(" ctr1="); serial_hex64(ctr1);
    serial_text(" count="); serial_hex32(fixedctr_msr_count(leaf0a_edx));
    bool ok = fixedctr_msr_ok(max_leaf, leaf0a_eax, leaf0a_edx, ctr0, ctr1);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
