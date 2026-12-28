/* adcx_face.c - s220 claim. */
#include "adcx_face.h"
#ifndef LONGOS_ADCX_FACE_HOST_TEST
#include "serial.h"
bool adcx_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 7u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    u32 leaf7_ebx = ebx;
    if(!adcx_face_gate(leaf7_ebx)) return false;
    u64 val = 0xFFFFFFFFFFFFFFFFull, carry;
    __asm__ volatile("clc; adcx %2, %0; setc %b1; movzbq %b1, %1"
                     : "+r"(val), "=&r"(carry) : "r"(1ull) : "cc");
    serial_text("[ADCX-FACE] ebx="); serial_hex32(leaf7_ebx);
    serial_text(" val="); serial_hex64(val);
    serial_text(" carry="); serial_hex64(carry);
    bool ok = adcx_face_ok(max_leaf, leaf7_ebx, val, carry);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
