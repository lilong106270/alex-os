#include "ide.h"
#include "block.h"
#include "types.h"
#include "serial.h"

/* PATA IDE driver (O25): legacy/native PCI IDE controllers
   (class 01/01) in polled PIO mode, LBA28. Covers the disks the
   AHCI/NVMe drivers cannot see - pre-SATA machines, IDE-only VMs,
   and the QEMU boot disk itself. Each ATA disk found becomes a
   block device; ATAPI (CD) units are skipped. */

#define R_DATA   0
#define R_ERR    1
#define R_COUNT  2
#define R_LBALO  3
#define R_LBAMID 4
#define R_LBAHI  5
#define R_DRIVE  6
#define R_STATUS 7
#define R_CMD    7
#define ST_BSY   0x80u
#define ST_DRDY  0x40u
#define ST_DF    0x20u
#define ST_DRQ   0x08u
#define ST_ERR   0x01u
#define CMD_READ  0x20
#define CMD_WRITE 0x30
#define CMD_FLUSH 0xEA
#define CMD_IDENT 0xEC
#define IDE_MAX_DRIVES 4

typedef struct {
    u16 base;          /* command block I/O base */
    u16 ctrl;          /* control block I/O base (alt status at +2) */
    u8 slave;
    u64 sectors;
    bool ready;
} ide_drive_t;

static ide_drive_t drives[IDE_MAX_DRIVES]; static u32 drive_n;
static u8 idbuf[512] __attribute__((aligned(512)));

static inline void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static inline u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline u16 inw(u16 p){ u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static void spin(u32 n){ for(u32 i = 0; i < n; i++) __asm__ volatile("pause"); }

static inline void pci_outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static u32 pci_cfg_rd(u8 b, u8 d, u8 f, u8 o){ u32 a = 0x80000000u | ((u32)b << 16) | ((u32)d << 11) | ((u32)f << 8) | (o & 0xfcu); pci_outl(0xcf8, a); u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"((u16)0xcfc)); return v; }
static void pci_cfg_wr(u8 b, u8 d, u8 f, u8 o, u32 v){ u32 a = 0x80000000u | ((u32)b << 16) | ((u32)d << 11) | ((u32)f << 8) | (o & 0xfcu); pci_outl(0xcf8, a); pci_outl(0xcfc, v); }

/* Poll STATUS until BSY clears (false on timeout). */
static bool wait_bsy(ide_drive_t *dv){
    for(u32 t = 0; t < 5000000; t++){
        if(!(inb(dv->base + R_STATUS) & ST_BSY)) return true;
        spin(1);
    }
    return false;
}
/* Poll until DRQ sets for a data transfer (false on ERR/DF/timeout). */
static bool wait_drq(ide_drive_t *dv){
    for(u32 t = 0; t < 5000000; t++){
        u8 st = inb(dv->base + R_STATUS);
        if(st & (ST_ERR | ST_DF)) return false;
        if(!(st & ST_BSY) && (st & ST_DRQ)) return true;
        spin(1);
    }
    return false;
}
static void select_drive(ide_drive_t *dv, u32 lba){
    outb(dv->base + R_DRIVE, (u8)(0xE0 | (dv->slave << 4) | ((lba >> 24) & 0x0F)));
    /* 400 ns settle: a few alt-status reads. */
    for(int i = 0; i < 8; i++) (void)inb(dv->ctrl + 2);
}

static bool drive_identify(ide_drive_t *dv){
    if(inb(dv->base + R_STATUS) == 0xFF) return false;        /* floating bus */
    select_drive(dv, 0);
    if(!wait_bsy(dv)) return false;
    outb(dv->base + R_COUNT, 0);
    outb(dv->base + R_LBALO, 0);
    outb(dv->base + R_LBAMID, 0);
    outb(dv->base + R_LBAHI, 0);
    outb(dv->base + R_CMD, CMD_IDENT);
    if(!wait_drq(dv)) return false;
    if(inb(dv->base + R_LBAMID) || inb(dv->base + R_LBAHI)) return false;  /* ATAPI signature */
    u16 *id = (u16*)idbuf;
    for(int i = 0; i < 256; i++) id[i] = inw(dv->base + R_DATA);
    u32 s28 = (u32)id[60] | ((u32)id[61] << 16);
    u64 s48 = (u64)id[100] | ((u64)id[101] << 16) | ((u64)id[102] << 32) | ((u64)id[103] << 48);
    dv->sectors = s28 ? s28 : s48;
    return dv->sectors > 0;
}

static bool drive_rw(ide_drive_t *dv, u64 lba, u32 count, void *buf, bool write){
    if(!dv->ready || !count || lba + count > dv->sectors) return false;
    u8 *p = (u8*)buf;
    while(count){
        u32 n = count > 256 ? 256 : count;
        if(!wait_bsy(dv)) return false;
        select_drive(dv, (u32)lba);
        outb(dv->base + R_COUNT, (u8)(n == 256 ? 0 : n));
        outb(dv->base + R_LBALO, (u8)lba);
        outb(dv->base + R_LBAMID, (u8)(lba >> 8));
        outb(dv->base + R_LBAHI, (u8)(lba >> 16));
        outb(dv->base + R_CMD, write ? CMD_WRITE : CMD_READ);
        for(u32 s = 0; s < n; s++){
            if(!wait_drq(dv)) return false;
            u16 *w = (u16*)(p + (u64)s * 512);
            if(write){ for(int i = 0; i < 256; i++) outw(dv->base + R_DATA, w[i]); }
            else     { for(int i = 0; i < 256; i++) w[i] = inw(dv->base + R_DATA); }
        }
        lba += n; count -= n; p += (u64)n * 512;
    }
    return true;
}
static bool drive_flush(ide_drive_t *dv){
    if(!wait_bsy(dv)) return false;
    select_drive(dv, 0);
    outb(dv->base + R_CMD, CMD_FLUSH);
    return wait_bsy(dv);
}
static bool rd(block_device_t *self, u64 l, u32 n, void *b){ ide_drive_t *dv = self ? self->ctx : 0; if(!dv || !b) return false; return drive_rw(dv, l, n, b, false); }
static bool wr(block_device_t *self, u64 l, u32 n, const void *b){ ide_drive_t *dv = self ? self->ctx : 0; if(!dv || !b) return false; return drive_rw(dv, l, n, (void*)b, true); }
static bool block_flush(void *ctx){ ide_drive_t *dv = ctx; return dv && drive_flush(dv); }

bool ide_probe(device_t *d){ return d && d->bus == DEV_BUS_PCI && d->class_code == 0x01 && d->subclass == 0x01; }
bool ide_start(device_t *d){
    if(!ide_probe(d)) return false;
    serial_text("[IDE INIT] PCI class match\r\n");
    u32 cmd = pci_cfg_rd(d->pci_bus, d->pci_dev, d->pci_func, 4);
    pci_cfg_wr(d->pci_bus, d->pci_dev, d->pci_func, 4, cmd | 0x00000005u);   /* I/O + bus master */
    u32 bar0 = pci_cfg_rd(d->pci_bus, d->pci_dev, d->pci_func, 0x10);
    u32 bar1 = pci_cfg_rd(d->pci_bus, d->pci_dev, d->pci_func, 0x14);
    u32 bar2 = pci_cfg_rd(d->pci_bus, d->pci_dev, d->pci_func, 0x18);
    u32 bar3 = pci_cfg_rd(d->pci_bus, d->pci_dev, d->pci_func, 0x1C);
    /* Legacy channels when the BARs are unset (compat mode), else the
       native BAR bases. */
    u16 bases[2], ctrls[2];
    bases[0] = (bar0 & ~3u) > 1 ? (u16)(bar0 & ~3u) : 0x1F0;
    ctrls[0] = (bar1 & ~3u) > 1 ? (u16)(bar1 & ~3u) : 0x3F6;
    bases[1] = (bar2 & ~3u) > 1 ? (u16)(bar2 & ~3u) : 0x170;
    ctrls[1] = (bar3 & ~3u) > 1 ? (u16)(bar3 & ~3u) : 0x376;
    bool any = false;
    for(int ch = 0; ch < 2; ch++){
        for(int sl = 0; sl < 2; sl++){
            if(drive_n >= IDE_MAX_DRIVES) break;
            ide_drive_t *dv = &drives[drive_n];
            dv->base = bases[ch]; dv->ctrl = ctrls[ch]; dv->slave = (u8)sl;
            dv->sectors = 0; dv->ready = false;
            if(!drive_identify(dv)) continue;
            dv->ready = true;
            block_device_t bd = { 0, 512, dv->sectors, rd, wr, dv, block_flush };
            if(!block_register(&bd)){ serial_text("[IDE INIT] FAIL block registry full\r\n"); return false; }
            drive_n++; any = true;
            serial_text("[IDE INIT] PASS ch="); serial_hex32((u32)ch);
            serial_text(" slave="); serial_hex32((u32)sl);
            serial_text(" sectors="); serial_hex64(dv->sectors); serial_text("\r\n");
        }
    }
    if(!any) serial_text("[IDE INIT] no ATA disks found\r\n");
    return any;
}
void ide_stop(device_t *d){ (void)d; }
driver_t ide_driver = { "ide", ide_probe, ide_start, ide_stop };
