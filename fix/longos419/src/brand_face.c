/* brand_face.c - s174 CPU brand-string claim. */
#include "brand_face.h"
#ifndef LONGOS_BRAND_FACE_HOST_TEST
#include "serial.h"
bool brand_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u));
    u32 max_ext = eax;
    if(max_ext < 0x80000004u) return false;
    char brand[49];
    for(u32 leaf = 0; leaf < 3; leaf++){
        __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                         : "a"(0x80000002u + leaf));
        u32 w[4] = { eax, ebx, ecx, edx };
        for(int i = 0; i < 4; i++)
            for(int j = 0; j < 4; j++)
                brand[leaf * 16 + i * 4 + j] = (char)((w[i] >> (8 * j)) & 0xFFu);
    }
    brand[48] = 0;
    /* trim leading spaces for print */
    char *p = brand;
    while(*p == ' ') p++;
    serial_text("[BRAND-FACE] maxext="); serial_hex32(max_ext);
    serial_text(" brand="); serial_text(p);
    bool ok = brand_face_ok(max_ext, brand, 48);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
