/* perfcap_msr.c - s203 claim. */
#include "perfcap_msr.h"
#ifndef LONGOS_PERFCAP_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool perfcap_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!perfcap_msr_gate(leaf1_edx)) return false;
    if(max_leaf < 0xAu) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0xAu), "c"(0u));
    if(!perfcap_msr_ver_ok(eax)) return false;
    u64 v = rdmsr64(PERFCAP_MSR_ID);
    serial_text("[PERFCAP-MSR] v="); serial_hex64(v);
    serial_text(" fmt="); serial_hex32(perfcap_msr_fmt(v));
    bool ok = perfcap_msr_ok(max_leaf, leaf1_edx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
