/* archcap_msr.c - s180 IA32_ARCH_CAPABILITIES claim. */
#include "archcap_msr.h"
#ifndef LONGOS_ARCHCAP_MSR_HOST_TEST
#include "serial.h"
bool archcap_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 7u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    u32 leaf7_edx = edx;
    if(!archcap_msr_gate(leaf7_edx)) return false;
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(ARCHCAP_MSR_ID));
    u64 v = ((u64)hi << 32) | lo;
    serial_text("[ARCHCAP-MSR] v="); serial_hex64(v);
    serial_text(" rdcl_no="); serial_hex32(archcap_msr_rdcl_no(v) ? 1u : 0u);
    bool ok = archcap_msr_ok(max_leaf, leaf7_edx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
