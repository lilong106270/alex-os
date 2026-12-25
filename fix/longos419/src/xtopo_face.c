/* xtopo_face.c - s177 extended-topology claim. */
#include "xtopo_face.h"
#ifndef LONGOS_XTOPO_FACE_HOST_TEST
#include "serial.h"
bool xtopo_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 0xBu) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0xBu), "c"(0u));
    serial_text("[XTOPO-FACE] shift="); serial_hex32(xtopo_face_shift(eax));
    serial_text(" logical="); serial_hex32(xtopo_face_logical(ebx));
    serial_text(" leveltype="); serial_hex32(xtopo_face_level_type(ecx));
    bool ok = xtopo_face_ok(max_leaf, ebx, ecx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
