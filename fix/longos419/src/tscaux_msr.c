/* tscaux_msr.c - s183 IA32_TSC_AUX claim. */
#include "tscaux_msr.h"
#ifndef LONGOS_TSCAUX_MSR_HOST_TEST
#include "serial.h"
bool tscaux_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u));
    u32 max_ext = eax;
    if(max_ext < 0x80000001u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000001u), "c"(0u));
    u32 ext_edx = edx;
    if(!tscaux_msr_gate(ext_edx)) return false;
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(TSCAUX_MSR_ID));
    u64 v = ((u64)hi << 32) | lo;
    serial_text("[TSCAUX-MSR] v="); serial_hex64(v);
    bool ok = tscaux_msr_ok(max_ext, ext_edx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
