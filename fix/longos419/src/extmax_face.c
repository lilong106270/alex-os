/* extmax_face.c - s212 claim. */
#include "extmax_face.h"
#ifndef LONGOS_EXTMAX_FACE_HOST_TEST
#include "serial.h"
bool extmax_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u), "c"(0u));
    u32 max_ext = eax;
    serial_text("[EXTMAX-FACE] maxext="); serial_hex32(max_ext);
    bool ok = extmax_face_ok(max_ext);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
