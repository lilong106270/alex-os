/* fdc2.c - s159 second FDC claim, polled.
   Silent when MSR floats 0xFF / never RQM
   (absent); present but failing is loud,
   never fatal. VERSION only, no DMA. */
#include "fdc2.h"
#ifndef FDC2_HOST_TEST
#include "serial.h"

static void outb(u16 p, u8 v){
    __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p));
}
static u8 inb(u16 p){
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static bool fdc2_send(u8 v){
    for(u32 t = 0; t < 200000u; t++){
        if(fdc2_msr_send_ready(inb(FDC2_MSR))){
            outb(FDC2_FIFO, v);
            return true;
        }
        __asm__ volatile("pause");
    }
    return false;
}
static bool fdc2_recv(u8 *v){
    for(u32 t = 0; t < 200000u; t++){
        if(fdc2_msr_recv_ready(inb(FDC2_MSR))){
            *v = inb(FDC2_FIFO);
            return true;
        }
        __asm__ volatile("pause");
    }
    return false;
}

bool fdc2_init(void){
    u8 msr = inb(FDC2_MSR);
    if(!fdc2_present(msr))
        return false;   /* absent: silent */
    u8 ver = 0;
    bool ok = fdc2_send(FDC2_CMD_VERSION) &&
              fdc2_recv(&ver) &&
              fdc2_version_ok(ver);
    serial_text("[FDC2] base=");
    serial_hex32(FDC2_BASE);
    serial_text(" msr=");
    serial_hex32(msr);
    serial_text(" ver=");
    serial_hex32(ver);
    if(ok)
        serial_text(" PASS (unverified on real hw)\r\n");
    else
        serial_text(" FAIL version (unverified on real hw)\r\n");
    return true;
}
#endif
