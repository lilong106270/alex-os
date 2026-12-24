/* pciserial2.c - s147 multiport PCI 16550 UARTs,
   per-port scratch + loopback selftest, banner on
   port 0. No device is silent; present is loud,
   never fatal. */
#include "pciserial2.h"
#ifndef PCISERIAL2_HOST_TEST
#include "pciserial.h"
#include "pci.h"
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }

static bool ps2_wait_lsr(u16 io, u8 mask){
    for(u32 t = 0; t < 2000000u; t++){
        if(inb((u16)(io + PS_LSR)) & mask) return true;
        __asm__ volatile("pause");
    }
    return false;
}

static bool ps2_port_test(u16 io, u8 tag){
    outb((u16)(io + PS_IER), 0);
    outb((u16)(io + PS_LCR), PS_LCR_DLAB);
    u16 div = pciserial_divisor(115200);
    outb((u16)(io + 0), (u8)div);
    outb((u16)(io + 1), (u8)(div >> 8));
    outb((u16)(io + PS_LCR), PS_LCR_8N1);
    outb((u16)(io + PS_FCR), 0xC7);
    outb((u16)(io + PS_MCR),
         PS_MCR_DTR | PS_MCR_RTS | PS_MCR_OUT2);
    outb((u16)(io + PS_SCR), tag);
    if(inb((u16)(io + PS_SCR)) != tag) return false;
    outb((u16)(io + PS_MCR),
         PS_MCR_DTR | PS_MCR_RTS | PS_MCR_OUT2 | PS_MCR_LOOP);
    bool ok = false;
    if(ps2_wait_lsr(io, PS_LSR_THRE)){
        outb((u16)(io + PS_THR), tag);
        if(ps2_wait_lsr(io, PS_LSR_DR))
            ok = inb((u16)(io + PS_RBR)) == tag;
    }
    outb((u16)(io + PS_MCR),
         PS_MCR_DTR | PS_MCR_RTS | PS_MCR_OUT2);
    return ok;
}

bool pciserial2_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv) continue;
        u32 ports = pciserial2_ports(dv->vendor, dv->device);
        if(!ports) continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x1u));
        u16 io0 = 0;
        for(u32 b = 0; b < 6; b++){
            if(!dv->bar_is_io[b] || !dv->bars[b]) continue;
            io0 = (u16)(dv->bars[b] & ~3ull);
            break;
        }
        u32 mask = 0, found = 0;
        if(io0){
            for(u32 n = 0; n < ports; n++){
                if(ps2_port_test(pciserial2_port_io(io0, n),
                                 (u8)(0xA0u + n)))
                    mask |= (1u << n);
                found++;
            }
        }
        serial_text("[PCISERIAL2] id=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" ports="); serial_hex32(ports);
        serial_text(" found="); serial_hex32(found);
        serial_text(" mask="); serial_hex32(mask);
        if(found == ports && pciserial2_mask_ok(ports, mask)){
            static const char banner[] = "ALEXS147\r\n";
            for(u32 k = 0; banner[k]; k++){
                if(!ps2_wait_lsr(io0, PS_LSR_THRE)) break;
                outb((u16)(io0 + PS_THR), (u8)banner[k]);
            }
            serial_text(" PASS (unverified on real hw)\r\n");
            return true;
        }
        serial_text(" FAIL\r\n");
        return false;
    }
    return false;   /* absent: silent */
}
#endif
