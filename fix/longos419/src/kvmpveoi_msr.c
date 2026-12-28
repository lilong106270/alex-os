/* kvmpveoi_msr.c - s217 claim. */
#include "kvmpveoi_msr.h"
#ifndef LONGOS_KVMPVEOI_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool kvmpveoi_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x40000000u), "c"(0u));
    u32 max_hv = eax;
    if(!kvmpveoi_msr_sig_ok(ebx, ecx, edx)) return false;
    if(max_hv < 0x40000001u || max_hv >= 0x40000100u) return false;
    u32 sig_ebx = ebx, sig_ecx = ecx, sig_edx = edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x40000001u), "c"(0u));
    u32 feat = eax;
    if(!kvmpveoi_msr_gate(feat)) return false;
    u64 v = rdmsr64(KVMPVEOI_MSR_ID);
    serial_text("[KVMPVEOI-MSR] feat="); serial_hex32(feat);
    serial_text(" v="); serial_hex64(v);
    bool ok = kvmpveoi_msr_ok(max_hv, sig_ebx, sig_ecx, sig_edx, feat, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
