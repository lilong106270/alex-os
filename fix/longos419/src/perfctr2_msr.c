/* perfctr2_msr.c - s191 IA32_PERFEVTSEL2/PMC2 claim. */
#include "perfctr2_msr.h"
#ifndef LONGOS_PERFCTR2_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool perfctr2_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 0x0Au) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x0Au), "c"(0u));
    u32 leaf0a_eax = eax;
    if(!perfctr2_msr_gate(leaf0a_eax)) return false;
    u64 evtsel = rdmsr64(PERFCTR2_EVTSEL_MSR_ID);
    u64 pmc = rdmsr64(PERFCTR2_PMC_MSR_ID);
    serial_text("[PERFCTR2-MSR] evtsel="); serial_hex64(evtsel);
    serial_text(" pmc="); serial_hex64(pmc);
    serial_text(" en="); serial_hex32(perfctr2_msr_en(evtsel));
    bool ok = perfctr2_msr_ok(max_leaf, leaf0a_eax, evtsel, pmc);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
