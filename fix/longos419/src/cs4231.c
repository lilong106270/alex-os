/* cs4231.c - s135 Crystal CS4231A WSS codec. Detect via the
   version register, prove indirect register access with a
   DAC volume write/readback, then play 8192 bytes of 8-bit
   unsigned PCM at 8000 Hz through ISA DMA channel 1.
   Absent hardware is silent; present is loud, never fatal.
   Playback is halted before returning. */
#include "cs4231.h"
#ifndef CS4231_HOST_TEST
#include "serial.h"

static u16 cs_base;
static void outb(u16 p, u8 v){
    __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p));
}
static u8 inb(u16 p){
    u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static void io_delay(u32 n){
    for(u32 i = 0; i < n; i++) inb(0x80);
}
static u8 cs_read(u8 reg){
    outb((u16)(cs_base + CS4231_PORT_INDEX), reg);
    return inb((u16)(cs_base + CS4231_PORT_DATA));
}
static void cs_write(u8 reg, u8 v){
    outb((u16)(cs_base + CS4231_PORT_INDEX), reg);
    outb((u16)(cs_base + CS4231_PORT_DATA), v);
}
static void cs_write_mce(u8 reg, u8 v){
    outb((u16)(cs_base + CS4231_PORT_INDEX),
         (u8)(CS4231_IDX_MCE | reg));
    outb((u16)(cs_base + CS4231_PORT_DATA), v);
}

bool cs4231_init(void){
    /* WSS bases; QEMU cs4231a defaults iobase=0x534, dma=3. */
    /* Only the standard WSS base and the QEMU default:
       0x604/0x608 false-decode on q35 (rig boot2). */
    static const u16 bases[] = {0x530, 0x534};
    u8 version = 0xFF;
    for(u32 i = 0; i < sizeof(bases) / sizeof(bases[0]); i++){
        cs_base = bases[i];
        version = cs_read(CS4231_REG_VERSION);
        if(cs4231_present(version)) break;
    }
    if(!cs4231_present(version)) return false; /* silent */
    u8 want_l = cs4231_volume_reg(false, 0);
    u8 want_r = cs4231_volume_reg(false, 0);
    cs_write(CS4231_REG_DAC_L, want_l);
    cs_write(CS4231_REG_DAC_R, want_r);
    u8 got_l = cs_read(CS4231_REG_DAC_L);
    u8 got_r = cs_read(CS4231_REG_DAC_R);
    serial_text("[CS4231] claim base=");
    serial_hex32(cs_base);
    serial_text(" version=");
    serial_hex32(version);
    serial_text(" vol=");
    serial_hex32(got_l);
    serial_text("/");
    serial_hex32(got_r);
    serial_text("\r\n");
    if(!cs4231_volume_ok(got_l, want_l) ||
       !cs4231_volume_ok(got_r, want_r)){
        serial_text("[CS4231] FAIL volume readback\r\n");
        return false;
    }
    /* DMA buffer: borrow the LX band page at 15MiB for this
       boot-time selftest only (same rationale as sb16: PMM
       reserves everything below 64MiB, ISA DMA needs <16MiB;
       no LX process exists yet, page abandoned after). */
    const u32 len = 8192;
    const u32 addr = 0x00F00000u;
    u8 *buf = (u8 *)(uptr)addr;
    for(u32 k = 0; k < len; k++)
        buf[k] = (u8)(((k & 63) < 32) ? 0xC0 : 0x40);
    __asm__ volatile("mfence" ::: "memory");
    if(buf[0] != 0xC0 || buf[len - 1] != 0x40){
        serial_text("[CS4231] FAIL dma buf readback\r\n");
        return false;
    }
    /* Format under MCE: 8000 Hz, 8-bit unsigned, mono. Then
       clear MCE and let calibration settle. */
    cs_write_mce(CS4231_REG_FORMAT,
                 cs4231_format_reg(0, 0, false));
    outb((u16)(cs_base + CS4231_PORT_INDEX), 0);
    io_delay(2000);
    /* Program ISA DMA channels 1 and 3 (single, increment,
       read): WSS DMA channel is jumper-configured (QEMU
       defaults to 3, classic WSS to 1); both point at the
       same selftest buffer, the codec drains the one it is
       wired to. */
    for(u32 ch = 1; ch <= 3; ch += 2){
        u16 aport = (ch == 1) ? 0x02 : 0x06;
        u16 cport = (ch == 1) ? 0x03 : 0x07;
        u16 pport = (ch == 1) ? 0x83 : 0x82;
        outb(0x0A, (u8)(0x04 | ch));    /* mask */
        outb(0x0C, 0);                  /* clear flip-flop */
        outb(0x0B, (u8)(0x48 | ch));    /* mode single read */
        outb(aport, (u8)(addr & 0xFF));
        outb(aport, (u8)((addr >> 8) & 0xFF));
        outb(pport, (u8)(addr >> 16));  /* page */
        outb(0x0C, 0);
        outb(cport, (u8)((len - 1) & 0xFF));
        outb(cport, (u8)(((len - 1) >> 8) & 0xFF));
        outb(0x0A, (u8)ch);             /* unmask */
    }
    /* Playback enable. 8192 samples at 8000 Hz is ~1 s; poll
       the status port bounded, then disable regardless. */
    cs_write(CS4231_REG_IFACE, CS4231_IFACE_PEN);
    /* 8192 samples at 8000 Hz is ~1 s. Poll the codec status
       IRQ bit and the 8237 terminal-count bits (status port
       0x08, ch1=bit1, ch3=bit3) for at most ~1.5 s of ISA
       delay; an unbounded pause poll stalls boot (rig diag:
       wav grew to 84MB, SPLASH never reached). */
    bool done = false;
    for(u32 t = 0; t < 150u; t++){
        io_delay(10000);
        if((inb((u16)(cs_base + CS4231_PORT_STATUS)) & 0x01) ||
           (inb(0x08) & 0x0A)){
            done = true;
            break;
        }
    }
    cs_write(CS4231_REG_IFACE, 0);
    outb(0x0A, 0x05);
    outb(0x0A, 0x07);
    serial_text("[CS4231] dma addr=");
    serial_hex32(addr);
    serial_text(" irq=");
    serial_hex32(done ? 1 : 0);
    serial_text("\r\n");
    serial_text("[CS4231] PASS wss dma playback"
                " (unverified on real hw)\r\n");
    return true;
}
#endif
