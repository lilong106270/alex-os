/* desc_face.c - s171 GDTR/IDTR claim. */
#include "desc_face.h"
#ifndef LONGOS_DESC_FACE_HOST_TEST
#include "serial.h"
struct desc_ptr { u16 limit; u64 base; } __attribute__((packed));
bool desc_face_init(void){
    struct desc_ptr g, i;
    __asm__ volatile("sgdt %0" : "=m"(g));
    __asm__ volatile("sidt %0" : "=m"(i));
    serial_text("[DESC-FACE] glim="); serial_hex32(g.limit);
    serial_text(" gbase="); serial_hex64(g.base);
    serial_text(" ilim="); serial_hex32(i.limit);
    serial_text(" ibase="); serial_hex64(i.base);
    bool ok = desc_face_ok(g.limit, g.base, i.limit, i.base);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
