/* dma_page.c - s168 DMA page registers claim. */
#include "dma_page.h"
#ifndef LONGOS_DMA_PAGE_HOST_TEST
#include "serial.h"
static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
bool dma_page_init(void){
    static const u16 ports[8] =
        {0x81, 0x82, 0x83, 0x87, 0x89, 0x8A, 0x8B, 0x8F};
    u8 pg[8];
    for(int i = 0; i < 8; i++) pg[i] = inb(ports[i]);
    if(!dma_page_present(pg)) return false;
    serial_text("[DMA-PAGE] pg=");
    for(int i = 0; i < 8; i++){
        serial_hex32(pg[i]);
        if(i != 7) serial_text(":");
    }
    serial_text(dma_page_face_ok(pg) ?
        " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return dma_page_face_ok(pg);
}
#endif
