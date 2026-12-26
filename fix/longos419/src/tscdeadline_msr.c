/* tscdeadline_msr.c - s183 IA32_TSC_DEADLINE claim. */
#include "tscdeadline_msr.h"
#ifndef LONGOS_TSCDEADLINE_MSR_HOST_TEST
#include "serial.h"
bool tscdeadline_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_ecx = ecx;
    if(!tscdeadline_msr_gate(leaf1_ecx)) return false;
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(TSCDEADLINE_MSR_ID));
    u64 v = ((u64)hi << 32) | lo;
    serial_text("[TSCDEADLINE-MSR] v="); serial_hex64(v);
    serial_text(" armed="); serial_hex32(tscdeadline_msr_armed(v) ? 1u : 0u);
    bool ok = tscdeadline_msr_ok(max_leaf, leaf1_ecx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
