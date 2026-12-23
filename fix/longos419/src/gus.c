/* gus.c - s136 Gravis Ultrasound GF1 claim. Reset sequence,
   DRAM poke/peek pattern, active-voices readback. Absent
   card reads 0xFF and stays silent; present card is loud,
   never fatal. */
#include "gus.h"
#ifndef GUS_HOST_TEST
#include "serial.h"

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
static void gus_reg_write8(u8 reg, u8 v){
    outb(GUS_REG_SELECT, reg);
    outb(GUS_DATA_HIGH, v);
}
static u8 gus_reg_read8(u8 reg){
    outb(GUS_REG_SELECT, reg);
    return inb(GUS_DATA_HIGH);
}
static void gus_reg_write16(u8 reg, u16 v){
    outb(GUS_REG_SELECT, reg);
    outb(GUS_DATA_LOW, (u8)v);
    outb(GUS_DATA_HIGH, (u8)(v >> 8));
}
static void gus_dram_addr(u32 addr){
    gus_reg_write16(GUS_R_DRAM_ADDR_LO, gus_dram_addr_lo(addr));
    gus_reg_write8(GUS_R_DRAM_ADDR_HI, gus_dram_addr_hi(addr));
}
static void gus_dram_poke(u32 addr, u8 v){
    gus_dram_addr(addr);
    outb(GUS_DRAM_DATA, v);
}
static u8 gus_dram_peek(u32 addr){
    gus_dram_addr(addr);
    return inb(GUS_DRAM_DATA);
}

bool gus_init(void){
    /* GF1 reset: hold, then run with DAC enabled. */
    gus_reg_write8(GUS_R_RESET, 0);
    io_delay(2000);
    gus_reg_write8(GUS_R_RESET, GUS_RESET_RUN | GUS_RESET_DAC);
    io_delay(2000);
    gus_dram_poke(0x00000, 0xA5);
    gus_dram_poke(0x00001, 0x5A);
    gus_dram_poke(0x10000, 0x3C);
    gus_dram_poke(0x10001, 0xC3);
    u8 a = gus_dram_peek(0x00000);
    u8 b = gus_dram_peek(0x00001);
    u8 c = gus_dram_peek(0x10000);
    u8 d = gus_dram_peek(0x10001);
    if(!gus_pattern_ok(a, b, c, d)){
        /* Absent card (0xFF reads) stays silent; a partial
           pattern is a present-but-wrong card, loud. */
        if(a == 0xFF && b == 0xFF && c == 0xFF && d == 0xFF)
            return false;
        serial_text("[GUS] FAIL dram a=");
        serial_hex32(a);
        serial_text(" b="); serial_hex32(b);
        serial_text(" c="); serial_hex32(c);
        serial_text(" d="); serial_hex32(d);
        serial_text("\r\n");
        return false;
    }
    /* Active voices: 14 voices encoded as (n-1)|0xC0.
       The register is write-only on GF1 (reads 0xFF in
       rig), so DRAM pattern is the claim evidence. */
    gus_reg_write8(GUS_R_ACTIVE_VOICES, (u8)(13 | 0xC0));
    u8 voices = gus_reg_read8(GUS_R_ACTIVE_VOICES);
    serial_text("[GUS] claim dram ok voices_rd=");
    serial_hex32(voices);
    serial_text("\r\n");
    serial_text("[GUS] PASS gf1 reset+dram"
                " (unverified on real hw)\r\n");
    return true;
}
#endif
