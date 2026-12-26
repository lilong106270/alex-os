/* tscadjust_msr.c - s188 IA32_TSC_ADJUST claim. */
#include "tscadjust_msr.h"
#ifndef LONGOS_TSCADJUST_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool tscadjust_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 7u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    u32 leaf7_ebx = ebx;
    if(!tscadjust_msr_gate(leaf7_ebx)) return false;
    u64 v = rdmsr64(TSCADJUST_MSR_ID);
    serial_text("[TSCADJUST-MSR] v="); serial_hex64(v);
    serial_text(" sign="); serial_hex32(tscadjust_msr_sign(v));
    bool ok = tscadjust_msr_ok(max_leaf, leaf7_ebx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
