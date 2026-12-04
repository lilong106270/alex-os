/* sdhci.c - SD Host Controller Interface (PCI 08/05) storage, o142.
 *
 * One controller, one card, PIO only: no ADMA/DMA, 1-bit bus, default
 * speed (25 MHz) after a 400 kHz identification clock. SD cards are
 * initialised with CMD0/8 + ACMD41; if that fails the MMC SEND_OP_COND
 * (CMD1) path runs instead, which is the eMMC init sequence on real
 * hardware (QEMU 8.2 ships no PCI eMMC device, so the CMD1 path is
 * written to spec but verified only by the SD path here).
 *
 * The block layer ops transfer one 512-byte block per command
 * (CMD17/CMD24): simple, and the completion semantics stay obvious -
 * the o36-5 lesson (completion queues are single-consumer) is honoured
 * by having exactly one polling consumer, this file's cmd engine.
 */
#include "sdhci.h"
#include "serial.h"
#include "block.h"

static void spin(u32 n){ for(u32 i = 0; i < n; i++) __asm__ volatile("pause"); }
static void settle(u32 ms){ spin(ms * 200000u); }
static void zero(void *p, u32 n){ u8 *x = (u8 *)p; for(u32 i = 0; i < n; i++) x[i] = 0; }

/* PCI config access (same pattern as ahci.c) */
static inline void pci_outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static u32 pci_cfg_rd(u8 b, u8 d, u8 f, u8 o){
    u32 a = 0x80000000u | ((u32)b << 16) | ((u32)d << 11) | ((u32)f << 8) | (o & 0xfcu);
    pci_outl(0xcf8, a); u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"((u16)0xcfc)); return v;
}
static void pci_cfg_wr(u8 b, u8 d, u8 f, u8 o, u32 v){
    u32 a = 0x80000000u | ((u32)b << 16) | ((u32)d << 11) | ((u32)f << 8) | (o & 0xfcu);
    pci_outl(0xcf8, a); pci_outl(0xcfc, v);
}

/* register offsets */
#define R_SDMA      0x00
#define R_BLKSIZE   0x04   /* u16 */
#define R_BLKCNT    0x06   /* u16 */
#define R_ARG       0x08
#define R_XFERMODE  0x0C   /* u16 */
#define R_CMD       0x0E   /* u16 */
#define R_RESP(n)   (0x10 + 4 * (n))
#define R_BUFFER    0x20
#define R_PRESENT   0x24
#define R_HOSTCTL1  0x28   /* u8 */
#define R_POWER     0x29   /* u8 */
#define R_CLKCTL    0x2C   /* u16 */
#define R_TIMEOUT   0x2E   /* u8 */
#define R_SWRESET   0x2F   /* u8 */
#define R_NIS       0x30   /* u16: normal interrupt status */
#define R_EIS       0x32   /* u16: error interrupt status */
#define R_NISEN     0x34
#define R_EISEN     0x36
#define R_CAPS_LO   0x40
#define R_CAPS_HI   0x44
#define R_VERSION   0xFE   /* u16 */

#define PRESENT_CMD_INHIBIT (1u << 0)
#define PRESENT_DAT_INHIBIT (1u << 1)
#define PRESENT_BWEN        (1u << 10)
#define PRESENT_BREN        (1u << 11)
#define PRESENT_INSERTED    (1u << 16)

#define NIS_CMD_DONE  (1u << 0)
#define NIS_XFER_DONE (1u << 1)
#define NIS_ERR       (1u << 15)

/* command register fields */
#define CMD_RESP_NONE  0u
#define CMD_RESP_136   1u
#define CMD_RESP_48    2u
#define CMD_RESP_48B   3u
#define CMD_CCCE       (1u << 3)
#define CMD_CICE       (1u << 4)
#define CMD_DATA       (1u << 5)

/* transfer mode fields */
#define XFER_BCEN      (1u << 1)   /* block count enable */
#define XFER_READ      (1u << 4)
#define XFER_MULTI     (1u << 5)

typedef struct {
    volatile u8 *mmio;
    u32 caps_lo, caps_hi;
    u32 base_mhz;          /* base clock from capabilities */
    u16 rca;
    bool sdhc;             /* block addressing (CCS) */
    bool mmc;              /* card came up through CMD1 */
    u64 blocks;            /* capacity in 512-byte blocks */
} sdhci_t;

static sdhci_t ctl;
static bool claimed;

/* Passive init trace for `hwprobe` (see sdhci.h). One record per
 * class 08/05 device offered to sdhci_start, filled in as the shared
 * init sequence walks it; the record outlives the attempt so a failed
 * or skipped controller still reports where it stopped. */
static sdhci_diag_t sdiag[SDHCI_DIAG_MAX];
static u32 sdiag_n;
static sdhci_diag_t *diag_new(device_t *d){
    if(sdiag_n >= SDHCI_DIAG_MAX) return 0;
    sdhci_diag_t *g = &sdiag[sdiag_n++];
    zero(g, sizeof(*g));
    g->bus = d->pci_bus; g->dev = d->pci_dev; g->func = d->pci_func;
    g->vendor = d->vendor_id; g->device = d->device_id;
    return g;
}
u32 sdhci_diag_count(void){ return sdiag_n; }
const sdhci_diag_t *sdhci_diag_get(u32 i){ return i < sdiag_n ? &sdiag[i] : 0; }

/* probe2 evidence: send_cmd records its outcome into the diag record
 * of the controller currently being started (the init walk is serial,
 * one controller at a time, so a single pointer suffices). */
static sdhci_diag_t *cur_dg;
static void note_cmd(u32 idx, u32 rc, u16 nis, u16 eis){
    if(!cur_dg) return;
    cur_dg->cmd_last = idx; cur_dg->cmd_rc = rc;
    cur_dg->cmd_nis = nis; cur_dg->cmd_eis = eis;
}

static u8  r8 (volatile u8 *b, u32 o){ return *(volatile u8 *)(b + o); }
static u16 r16(volatile u8 *b, u32 o){ return *(volatile u16 *)(b + o); }
static u32 r32(volatile u8 *b, u32 o){ return *(volatile u32 *)(b + o); }
static void w8 (volatile u8 *b, u32 o, u8 v){ *(volatile u8 *)(b + o) = v; }
static void w16(volatile u8 *b, u32 o, u16 v){ *(volatile u16 *)(b + o) = v; }
static void w32(volatile u8 *b, u32 o, u32 v){ *(volatile u32 *)(b + o) = v; }

/* Set SDCLK: v3-style 10-bit divider, divisor = 2*D (D=0 means 1). */
static bool set_clock(sdhci_t *c, u32 target_khz){
    u32 base_khz = c->base_mhz * 1000;
    if(!base_khz) return false;
    u32 div = 1;
    while(base_khz / div > target_khz && div < 2048) div <<= 1;
    u32 d = (div == 1) ? 0 : (div >> 1);
    u16 clk = (u16)(((d & 0xff) << 8) | (((d >> 8) & 0x3) << 6) | 0x1);
    w16(c->mmio, R_CLKCTL, clk);                       /* ICE on */
    u32 guard = 1000000;
    while(!(r16(c->mmio, R_CLKCTL) & 0x2)){ if(!guard--) return false; spin(1); }
    w16(c->mmio, R_CLKCTL, (u16)(clk | 0x4));          /* SDCLK on */
    return true;
}

static void reset_lines(sdhci_t *c, bool cmd, bool dat){
    u8 v = 0;
    if(cmd) v |= 0x2;
    if(dat) v |= 0x4;
    if(!v) return;
    w8(c->mmio, R_SWRESET, v);
    u32 guard = 1000000;
    while((r8(c->mmio, R_SWRESET) & v) && guard--) spin(1);
}

/* Issue a command. resp points at 4 words for R2, 1 word otherwise.
 * Returns 0 on success, -1 on error/timeout. */
static int send_cmd(sdhci_t *c, u32 idx, u32 arg, u32 resp_type,
                    bool cice, bool ccce, u32 *resp){
    u32 guard = 200000000u;
    while(r32(c->mmio, R_PRESENT) & PRESENT_CMD_INHIBIT){
        if(!guard--){ note_cmd(idx, 2, r16(c->mmio, R_NIS), r16(c->mmio, R_EIS)); return -1; }
        spin(1);
    }
    w16(c->mmio, R_NIS, 0xffff);
    w16(c->mmio, R_EIS, 0xffff);
    w32(c->mmio, R_ARG, arg);
    u16 cmd = (u16)((idx << 8) | resp_type
              | (cice ? CMD_CICE : 0) | (ccce ? CMD_CCCE : 0));
    w16(c->mmio, R_CMD, cmd);
    guard = 200000000u;
    for(;;){
        u16 nis = r16(c->mmio, R_NIS);
        if(nis & NIS_ERR) break;
        if(nis & NIS_CMD_DONE){
            if(resp){
                resp[0] = r32(c->mmio, R_RESP(0));
                if(resp_type == CMD_RESP_136){
                    resp[1] = r32(c->mmio, R_RESP(1));
                    resp[2] = r32(c->mmio, R_RESP(2));
                    resp[3] = r32(c->mmio, R_RESP(3));
                }
            }
            note_cmd(idx, 0, nis, r16(c->mmio, R_EIS));
            w16(c->mmio, R_NIS, NIS_CMD_DONE);
            return 0;
        }
        if(!guard--){ note_cmd(idx, 2, r16(c->mmio, R_NIS), r16(c->mmio, R_EIS)); reset_lines(c, true, true); return -1; }
        spin(1);
    }
    note_cmd(idx, 1, r16(c->mmio, R_NIS), r16(c->mmio, R_EIS));
    reset_lines(c, true, true);
    return -1;
}

/* One 512-byte PIO block transfer via CMD17 (read) or CMD24 (write). */
static bool xfer_block(sdhci_t *c, bool read, u64 lba, void *buf){
    u32 guard = 200000000u;
    while(r32(c->mmio, R_PRESENT) & PRESENT_DAT_INHIBIT){
        if(!guard--) return false; spin(1);
    }
    w16(c->mmio, R_BLKSIZE, 512);
    w16(c->mmio, R_BLKCNT, 1);
    w16(c->mmio, R_XFERMODE, (u16)(XFER_BCEN | (read ? XFER_READ : 0)));
    w16(c->mmio, R_NIS, 0xffff);
    w16(c->mmio, R_EIS, 0xffff);
    u32 arg = c->sdhc ? (u32)lba : (u32)(lba * 512);
    w32(c->mmio, R_ARG, arg);
    u16 cmd = (u16)(((read ? 17u : 24u) << 8) | CMD_RESP_48 | CMD_CICE
              | CMD_CCCE | CMD_DATA);
    w16(c->mmio, R_CMD, cmd);
    guard = 200000000u;
    bool cmd_done = false;
    while(guard--){
        u16 nis = r16(c->mmio, R_NIS);
        if(nis & NIS_ERR){ reset_lines(c, true, true); return false; }
        if(nis & NIS_CMD_DONE){ cmd_done = true; break; }
        spin(1);
    }
    if(!cmd_done){ reset_lines(c, true, true); return false; }
    /* wait for the buffer-ready state, then move 128 words */
    u32 ready = read ? PRESENT_BREN : PRESENT_BWEN;
    guard = 200000000u;
    while(!(r32(c->mmio, R_PRESENT) & ready)){
        if(r16(c->mmio, R_NIS) & NIS_ERR){ reset_lines(c, true, true); return false; }
        if(!guard--){ reset_lines(c, true, true); return false; }
        spin(1);
    }
    u32 *w = (u32 *)buf;
    if(read){ for(int i = 0; i < 128; i++) w[i] = r32(c->mmio, R_BUFFER); }
    else    { for(int i = 0; i < 128; i++) w32(c->mmio, R_BUFFER, w[i]); }
    guard = 200000000u;
    while(guard--){
        u16 nis = r16(c->mmio, R_NIS);
        if(nis & NIS_ERR){ reset_lines(c, true, true); return false; }
        if(nis & NIS_XFER_DONE){ w16(c->mmio, R_NIS, NIS_XFER_DONE); return true; }
        spin(1);
    }
    reset_lines(c, true, true);
    return false;
}

static bool blk_read(block_device_t *self, u64 l, u32 n, void *b){
    sdhci_t *c = self ? (sdhci_t *)self->ctx : 0;
    if(!c || !b) return false;
    u8 *p = (u8 *)b;
    for(u32 i = 0; i < n; i++)
        if(!xfer_block(c, true, l + i, p + (u32)i * 512)) return false;
    return true;
}
static bool blk_write(block_device_t *self, u64 l, u32 n, const void *b){
    sdhci_t *c = self ? (sdhci_t *)self->ctx : 0;
    if(!c || !b) return false;
    const u8 *p = (const u8 *)b;
    for(u32 i = 0; i < n; i++)
        if(!xfer_block(c, false, l + i, (void *)(p + (u32)i * 512))) return false;
    return true;
}
static bool blk_flush(void *ctx){ (void)ctx; return true; }

bool sdhci_probe(device_t *d){
    return d && d->bus == DEV_BUS_PCI && d->class_code == 0x08
        && d->subclass == 0x05;
}

bool sdhci_start(device_t *d){
    if(!sdhci_probe(d)) return false;
    sdhci_diag_t *dg = diag_new(d);
    cur_dg = dg;
    if(claimed){ if(dg) dg->fail = 1; return false; }
    u32 bar0 = pci_cfg_rd(d->pci_bus, d->pci_dev, d->pci_func, 0x10);
    if(dg) dg->bar0 = bar0;
    if(!bar0 || (bar0 & 1)){ if(dg) dg->fail = 2; serial_text("[SDHCI] FAIL BAR0 missing/IO\r\n"); return false; }
    u32 cmdreg = pci_cfg_rd(d->pci_bus, d->pci_dev, d->pci_func, 4);
    pci_cfg_wr(d->pci_bus, d->pci_dev, d->pci_func, 4, cmdreg | 0x00000006u);
    zero(&ctl, sizeof(ctl));
    ctl.mmio = (volatile u8 *)(uptr)(bar0 & ~0xfu);
    volatile u8 *m = ctl.mmio;

    ctl.caps_lo = r32(m, R_CAPS_LO);
    ctl.caps_hi = r32(m, R_CAPS_HI);
    ctl.base_mhz = (ctl.caps_lo >> 8) & 0xff;
    if(dg){
        dg->caps_lo = ctl.caps_lo; dg->caps_hi = ctl.caps_hi;
        dg->base_mhz = ctl.base_mhz;
        dg->version = r16(m, R_VERSION);
        dg->stage = 1;
    }
    serial_text("[SDHCI] caps="); serial_hex32(ctl.caps_lo);
    serial_text(" base="); serial_hex32(ctl.base_mhz);
    serial_text("MHz ver="); serial_hex32(r16(m, R_VERSION) & 0xff);
    serial_text("\r\n");
    if(!ctl.base_mhz){ if(dg) dg->fail = 3; serial_text("[SDHCI] FAIL no base clock in caps\r\n"); return false; }
    if(dg) dg->stage = 2;
    if(dg) dg->present = r32(m, R_PRESENT);
    if(!(r32(m, R_PRESENT) & PRESENT_INSERTED)){
        if(dg) dg->fail = 4;
        serial_text("[SDHCI] no card inserted\r\n"); return false;
    }
    if(dg) dg->stage = 3;

    /* software reset all, then bring the clock up slow for ID */
    w8(m, R_SWRESET, 0x1);
    { u32 g = 1000000; while((r8(m, R_SWRESET) & 0x1) && g--) spin(1); }
    w16(m, R_NISEN, 0xffff); w16(m, R_EISEN, 0xffff);
    w8(m, R_TIMEOUT, 0x0e);
    if(!set_clock(&ctl, 400)){ if(dg) dg->fail = 5; serial_text("[SDHCI] FAIL clock\r\n"); return false; }
    if(dg) dg->stage = 4;
    /* Bus voltage is negotiated from caps, highest first - never a
     * hard 3.3V gate. Braswell's eMMC port is 1.8V-only signalling by
     * design (caps bit24=0, bit26=1) and Linux's byt_emmc path derives
     * the voltage from caps the same way; the old gate killed that
     * port before a single command was issued (realhw analysis H0).
     * POWER low nibble: 3.3V -> 0x0f, 3.0V -> 0x0d, 1.8V -> 0x0b
     * (voltage select bits + bus power on). No voltage bit at all in
     * caps is the only true failure left here. */
    u8 pwr = 0;
    if(ctl.caps_lo & (1u << 24)) pwr = 0x0f;
    else if(ctl.caps_lo & (1u << 25)) pwr = 0x0d;
    else if(ctl.caps_lo & (1u << 26)) pwr = 0x0b;
    if(!pwr){ if(dg) dg->fail = 6; serial_text("[SDHCI] FAIL no bus voltage in caps\r\n"); return false; }
    w8(m, R_POWER, pwr);
    settle(10);
    if(dg){ dg->stage = 5; dg->power = r8(m, R_POWER); }

    u32 resp[4];
    bool sd_ok = false, have_id = false;
    ctl.mmc = false; ctl.sdhc = false;
    /* Intel BSW eMMC port (8086:2294): the card is soldered MMC, so
     * the SD probe is pure downside - CMD8 is SEND_EXT_CSD on an MMC
     * card, illegal in idle state and carrying a data phase that can
     * poison the fallback. Go straight to the CMD1 path (analysis
     * report candidate 3a). Other controllers keep the SD-first walk. */
    bool mmc_quirk = (d->vendor_id == 0x8086 && d->device_id == 0x2294);
    if(dg) dg->mmc_quirk = mmc_quirk ? 1 : 0;
    if(!mmc_quirk && send_cmd(&ctl, 0, 0, CMD_RESP_NONE, false, false, 0) == 0){
        if(dg) dg->stage = 6;
        u32 r7 = 0;
        bool v2 = send_cmd(&ctl, 8, 0x1aa, CMD_RESP_48, true, true, &r7) == 0
               && (r7 & 0xfff) == 0x1aa;
        if(dg){ dg->stage = 7; dg->cmd8_r7 = r7; dg->cmd8_ok = v2 ? 1 : 0; }
        /* ACMD41: CMD55 + CMD41 until the busy bit sets (OCR bit31) */
        for(int i = 0; i < 200 && !sd_ok; i++){
            u32 r1 = 0;
            if(send_cmd(&ctl, 55, 0, CMD_RESP_48, true, true, &r1) != 0) break;
            u32 ocr = 0;
            if(send_cmd(&ctl, 41, v2 ? 0x40ff8000u : 0x00ff8000u,
                        CMD_RESP_48, false, false, &ocr) != 0) break;
            if(dg){ dg->acmd_rounds++; dg->acmd_ocr_last = ocr; }
            if(ocr & 0x80000000u){ sd_ok = true; ctl.sdhc = (ocr & 0x40000000u) != 0; }
            else settle(10);
        }
        if(sd_ok && dg) dg->stage = 8;
    }
    if(!sd_ok){
        /* MMC/eMMC fallback: CMD1 SEND_OP_COND */
        if(dg) dg->fb_mmc = 1;
        { int fc0 = send_cmd(&ctl, 0, 0, CMD_RESP_NONE, false, false, 0);
          if(dg) dg->fb_cmd0 = (fc0 == 0) ? 1 : 2;
          if(fc0 != 0) goto nocard; }
        for(int i = 0; i < 200 && !sd_ok; i++){
            u32 ocr = 0;
            /* OCR window: sector mode + 2.7-3.6V + bit7 low-voltage
             * range (1.65-1.95V). A 1.8V-only port's card answers in
             * the low window; without bit7 the poll would run dry. */
            if(send_cmd(&ctl, 1, 0x40ff8080u, CMD_RESP_48, false, false, &ocr) != 0) break;
            if(dg){
                dg->cmd1_rounds++;
                if(dg->cmd1_ocr_n < SDHCI_DIAG_OCR_MAX)
                    dg->cmd1_ocr[dg->cmd1_ocr_n++] = ocr;
            }
            if(ocr & 0x80000000u){ sd_ok = true; ctl.mmc = true; ctl.sdhc = (ocr & 0x40000000u) != 0; }
            else settle(10);
        }
        if(!sd_ok) goto nocard;
        if(dg) dg->stage = 9;
    }
    /* identification: CID, RCA, CSD */
    if(send_cmd(&ctl, 2, 0, CMD_RESP_136, false, true, resp) != 0) goto nocard;
    if(dg) dg->stage = 10;
    {
        u32 rr = 0;
        if(send_cmd(&ctl, 3, 0, CMD_RESP_48, true, true, &rr) != 0) goto nocard;
        ctl.rca = ctl.mmc ? 1 : (u16)(rr >> 16);
        if(ctl.mmc)    /* MMC assigns RCA via CMD3 argument */
            send_cmd(&ctl, 3, (u32)ctl.rca << 16, CMD_RESP_48, true, true, &rr);
    }
    if(dg) dg->stage = 11;
    if(send_cmd(&ctl, 9, (u32)ctl.rca << 16, CMD_RESP_136, false, true, resp) != 0)
        goto nocard;
    have_id = true;
    /* Capacity from CSD. Rebuild the 16 CSD bytes first: the SDHCI
       packs an R2 response as resp3 = wire bytes 0..2 (in bits 23..8,
       low byte zero), resp2 = bytes 3..6, resp1 = bytes 7..10,
       resp0 = bytes 11..14; wire byte 15 (format/CRC) is dropped and
       holds no capacity fields. CSD bit n then lives in byte
       (127-n)/8 at bit n%8, byte 0 being bits 127..120. (Verified
       against QEMU sd.c's CSD construction: a 64 MiB SDSC card has
       C_SIZE=255, C_SIZE_MULT=7, READ_BL_LEN=9 -> 131072 blocks.) */
    {
        u8 cb[16];
        cb[0] = (u8)(resp[3] >> 16); cb[1] = (u8)(resp[3] >> 8);
        cb[2] = (u8)resp[3];
        cb[3] = (u8)(resp[2] >> 24); cb[4] = (u8)(resp[2] >> 16);
        cb[5] = (u8)(resp[2] >> 8);  cb[6] = (u8)resp[2];
        cb[7] = (u8)(resp[1] >> 24); cb[8] = (u8)(resp[1] >> 16);
        cb[9] = (u8)(resp[1] >> 8);  cb[10] = (u8)resp[1];
        cb[11] = (u8)(resp[0] >> 24); cb[12] = (u8)(resp[0] >> 16);
        cb[13] = (u8)(resp[0] >> 8);  cb[14] = (u8)resp[0];
        cb[15] = 0;
        #define CSDBIT(n) ((u32)((cb[(127 - (n)) >> 3] >> ((n) & 7)) & 1))
        #define CSDFIELD(hi, lo) ({ u32 _v = 0; for(int _b = (hi); _b >= (lo); _b--) _v = (_v << 1) | CSDBIT(_b); _v; })
        u32 structure = CSDFIELD(127, 126);
        if(structure == 1){                    /* CSD v2: SDHC/SDXC */
            u32 csize = CSDFIELD(69, 48);
            ctl.blocks = ((u64)csize + 1) * 1024;
            ctl.sdhc = true;
        } else {                               /* CSD v1: SDSC / MMC */
            u32 bl_len = CSDFIELD(83, 80);
            u32 csize = CSDFIELD(73, 62);
            u32 mult = CSDFIELD(49, 47);
            u64 bytes = ((u64)csize + 1) << (mult + 2);
            bytes <<= bl_len;
            ctl.blocks = bytes / 512;
        }
        #undef CSDBIT
        #undef CSDFIELD
    }
    if(dg){ dg->stage = 12; dg->blocks = ctl.blocks; dg->mmc = ctl.mmc; dg->sdhc = ctl.sdhc; }
    if(send_cmd(&ctl, 7, (u32)ctl.rca << 16, CMD_RESP_48B, true, true, resp) != 0)
        goto nocard;
    if(dg) dg->stage = 13;
    if(send_cmd(&ctl, 16, 512, CMD_RESP_48, true, true, resp) != 0)
        goto nocard;
    if(dg) dg->stage = 14;
    if(!set_clock(&ctl, 25000)) serial_text("[SDHCI] warn: 25MHz clock failed\r\n");
    if(dg) dg->stage = 15;

    {
        block_device_t bd = { 0, 512, ctl.blocks, blk_read, blk_write, &ctl, blk_flush };
        if(!block_register(&bd)){ if(dg) dg->fail = 9; serial_text("[SDHCI] FAIL block registry full\r\n"); return false; }
    }
    claimed = true;
    if(dg){ dg->stage = 16; dg->fail = 0; }
    serial_text("[SDHCI] card "); serial_text(ctl.mmc ? "MMC" : (ctl.sdhc ? "SDHC" : "SDSC"));
    serial_text(" rca="); serial_hex32(ctl.rca);
    serial_text(" blocks="); serial_hex64(ctl.blocks);
    serial_text(" ready\r\n");
    return true;

nocard:
    if(dg && !dg->fail) dg->fail = have_id ? 8 : 7;
    serial_text("[SDHCI] FAIL card init");
    serial_text(have_id ? " (post-id)\r\n" : "\r\n");
    return false;
}

void sdhci_stop(device_t *d){ (void)d; }
driver_t sdhci_driver = { "sdhci", sdhci_probe, sdhci_start, sdhci_stop };
