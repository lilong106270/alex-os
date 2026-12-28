/* cr2_face.c - s216 claim. */
#include "cr2_face.h"
#ifndef LONGOS_CR2_FACE_HOST_TEST
#include "serial.h"
bool cr2_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(!cr2_face_gate(max_leaf)) return false;
    u64 cr2;
    __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
    serial_text("[CR2-FACE] max="); serial_hex32(max_leaf);
    serial_text(" cr2="); serial_hex64(cr2);
    bool ok = cr2_face_ok(max_leaf, cr2);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
