/* fsgsbase_msr.c - s184 IA32_FS_BASE/GS_BASE claim. */
#include "fsgsbase_msr.h"
#ifndef LONGOS_FSGSBASE_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool fsgsbase_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u));
    u32 max_ext = eax;
    if(max_ext < 0x80000001u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000001u), "c"(0u));
    u32 ext_edx = edx;
    if(!fsgsbase_msr_gate(ext_edx)) return false;
    u64 fs = rdmsr64(FS_BASE_MSR_ID);
    u64 gs = rdmsr64(GS_BASE_MSR_ID);
    serial_text("[FSGSBASE-MSR] fs="); serial_hex64(fs);
    serial_text(" gs="); serial_hex64(gs);
    bool ok = fsgsbase_msr_ok(max_ext, ext_edx, fs, gs);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
