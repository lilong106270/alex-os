/* ioapic_face.c - s172 IOAPIC ID/version claim. */
#include "ioapic_face.h"
#ifndef LONGOS_IOAPIC_FACE_HOST_TEST
#include "ioapic.h"
#include "serial.h"
static u32 ioapic_face_rreg(u64 phys, u32 reg){
    *(volatile u32 *)(uptr)phys = reg;
    return *(volatile u32 *)(uptr)(phys + 0x10);
}
bool ioapic_face_init(void){
    u32 count = ioapic_count();
    if(count == 0) return false;
    const ioapic_t *x = ioapic_get(0);
    if(!x || x->phys == 0) return false;
    u32 id = ioapic_face_rreg(x->phys, 0);
    u32 version = ioapic_face_rreg(x->phys, 1);
    serial_text("[IOAPIC-FACE] phys="); serial_hex64(x->phys);
    serial_text(" id="); serial_hex32(id);
    serial_text(" ver="); serial_hex32(version);
    serial_text(" maxredir="); serial_hex32(x->max_redir);
    bool ok = ioapic_face_ok(count, x->phys, id, version, x->max_redir);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
