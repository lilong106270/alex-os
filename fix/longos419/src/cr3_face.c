/* cr3_face.c - s214 claim. */
#include "cr3_face.h"
#ifndef LONGOS_CR3_FACE_HOST_TEST
#include "serial.h"
bool cr3_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    u64 cr3;
    __asm__ volatile("mov %%cr3,%0" : "=r"(cr3));
    serial_text("[CR3-FACE] cr3="); serial_hex64(cr3);
    serial_text(" base="); serial_hex64(cr3_face_base(cr3));
    bool ok = cr3_face_ok(max_leaf, cr3);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
