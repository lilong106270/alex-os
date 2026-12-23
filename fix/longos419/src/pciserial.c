/* pciserial.c - s134 PCI 16550 UART, scratch + loopback
   selftest, then a banner to the host chardev. No device is
   silent; a present device is loud, never fatal. */
#include "pciserial.h"
#ifndef PCISERIAL_HOST_TEST
#include "pci.h"
#include "serial.h"

static u32 ps_magic;
static bool ps_ready;

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }

static bool ps_wait_lsr(u16 io, u8 mask){
    for(u32 t = 0; t < 2000000u; t++){
        if(inb((u16)(io + PS_LSR)) & mask) return true;
        __asm__ volatile("pause");
    }
    return false;
}

bool pciserial_init(void){
    if(ps_magic == 0x13400003u) return ps_ready;
    ps_magic = 0x13400003u;
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !pciserial_id_match(dv->vendor, dv->device))
            continue;
        u16 io = 0;
        for(u32 b = 0; b < 6; b++)
            if(dv->bar_is_io[b] && dv->bars[b]){
                io = (u16)(dv->bars[b] & ~3ull);
                break;
            }
        if(!io) continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x1));
        /* 115200 8N1, FIFO on, interrupts off (polled). */
        outb((u16)(io + PS_IER), 0);
        outb((u16)(io + PS_LCR), PS_LCR_DLAB);
        u16 div = pciserial_divisor(115200);
        outb((u16)(io + 0), (u8)div);
        outb((u16)(io + 1), (u8)(div >> 8));
        outb((u16)(io + PS_LCR), PS_LCR_8N1);
        outb((u16)(io + PS_FCR), 0xC7);
        outb((u16)(io + PS_MCR),
             PS_MCR_DTR | PS_MCR_RTS | PS_MCR_OUT2);
        /* Scratch register write/readback. */
        outb((u16)(io + PS_SCR), 0x5A);
        u8 scr = inb((u16)(io + PS_SCR));
        /* Loopback: THR byte must come back in RBR. */
        outb((u16)(io + PS_MCR),
             PS_MCR_DTR | PS_MCR_RTS | PS_MCR_OUT2 | PS_MCR_LOOP);
        bool loop_ok = false;
        if(ps_wait_lsr(io, PS_LSR_THRE)){
            outb((u16)(io + PS_THR), 0xA5);
            if(ps_wait_lsr(io, PS_LSR_DR))
                loop_ok = inb((u16)(io + PS_RBR)) == 0xA5;
        }
        outb((u16)(io + PS_MCR),
             PS_MCR_DTR | PS_MCR_RTS | PS_MCR_OUT2);
        serial_text("[PCISERIAL] claim io=");
        serial_hex32(io);
        serial_text(" scr=");
        serial_hex32(scr);
        serial_text(" loop=");
        serial_hex32(loop_ok ? 1 : 0);
        serial_text("\r\n");
        if(scr != 0x5A || !loop_ok){
            serial_text("[PCISERIAL] FAIL selftest\r\n");
            return false;
        }
        static const char banner[] = "ALEXS134\r\n";
        for(u32 k = 0; banner[k]; k++){
            if(!ps_wait_lsr(io, PS_LSR_THRE)) break;
            outb((u16)(io + PS_THR), (u8)banner[k]);
        }
        ps_ready = true;
        serial_text("[PCISERIAL] PASS (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
