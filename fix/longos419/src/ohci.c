#include "ohci.h"
#include "serial.h"
#include "usb_desc.h"    /* parse config descriptors for HID endpoints */
#include "usb_input.h"   /* input_keyboard/input_mouse shared queue */
#include "usb_hub.h"     /* s121: hub descriptor parse */
#include "usb_msc.h"     /* s122: BOT CBW/CSW pure helpers */

/* OHCI host controller driver (s120 P7): PCI class 0C/03/10.
 *
 * Controller takeover (HCR reset, HCCA, frame interval, operational),
 * root-hub port power/reset, control enumeration on the control list,
 * HID interrupt endpoints on the periodic list (HCCA table entry 0,
 * 1 ms). All waits are busy polls: start() runs from device_pci_scan
 * inside kernel_main before interrupts/tick are up (same discipline
 * as ehci.c/uhci.c). DMA structures are static and identity-mapped
 * low memory, same assumption as the EHCI/UHCI drivers. */

static inline void pci_outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u32 pci_inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static u32 pcfg(device_t *d, u8 o){ u32 a = 0x80000000u | ((u32)d->pci_bus << 16) | ((u32)d->pci_dev << 11) | ((u32)d->pci_func << 8) | (o & 0xfcu); pci_outl(0xcf8, a); return pci_inl(0xcfc); }
static void pcfgw(device_t *d, u8 o, u32 v){ u32 a = 0x80000000u | ((u32)d->pci_bus << 16) | ((u32)d->pci_dev << 11) | ((u32)d->pci_func << 8) | (o & 0xfcu); pci_outl(0xcf8, a); pci_outl(0xcfc, v); }

static void spin(u32 n){ for(u32 i = 0; i < n; i++) __asm__ volatile("pause"); }
static void settle(u32 ms){ spin(ms * 200000u); }

static volatile u8 *mmio;
static u32 nports;
static bool present;
static bool port_conn[16];
static u16 dev_vid[16], dev_pid[16];
static bool dev_ok[16];

static u32 R(u32 o){ return *(volatile u32 *)(mmio + o); }
static void W(u32 o, u32 v){ *(volatile u32 *)(mmio + o) = v; }

/* operational register offsets (OHCI spec 7.1) */
#define HC_CONTROL       0x04
#define HC_CMDSTATUS     0x08
#define HC_INTRSTATUS    0x0c
#define HC_INTRENABLE    0x10
#define HC_INTRDISABLE   0x14
#define HC_HCCA          0x18
#define HC_CTRLHEADED    0x20
#define HC_CTRLCURRENTED 0x24
#define HC_BULKHEADED    0x28
#define HC_BULKCURRENTED 0x2c
#define HC_DONEHEAD      0x30
#define HC_FMINTERVAL    0x34
#define HC_FMNUMBER      0x3c
#define HC_PERIODICSTART 0x40
#define HC_LSTHRESHOLD   0x44
#define HC_RHDESCA       0x48
#define HC_RHDESCB       0x4c
#define HC_RHSTATUS      0x50
#define HC_RHPORT(n)     (0x54 + ((n) - 1) * 4)

/* HcControl bits */
#define CTL_PLE  (1u << 2)   /* periodic list enable */
#define CTL_CLE  (1u << 4)   /* control list enable */
#define CTL_BLE  (1u << 5)   /* bulk list enable */
#define CTL_HCFS_SHIFT 6     /* 0 reset 1 resume 2 operational 3 suspend */
/* HcCommandStatus bits */
#define CMD_HCR  (1u << 0)
#define CMD_CLF  (1u << 1)
#define CMD_BLF  (1u << 2)   /* bulk list filled */
/* HcRhPortStatus bits (read side; write side in comments) */
#define PS_CCS   (1u << 0)   /* connected;      write: clear enable */
#define PS_PES   (1u << 1)   /* enabled;        write: set enable */
#define PS_PRS   (1u << 4)   /* reset active;   write: set reset */
#define PS_PPS   (1u << 8)   /* powered;        write: set power */
#define PS_LSDA  (1u << 9)   /* low speed;      write: clear power */
#define PS_CSC   (1u << 16)
#define PS_PESC  (1u << 17)
#define PS_PRSC  (1u << 20)

/* HCCA: 256B aligned; interrupt table[32], frame number @0x80,
 * done head @0x84. */
static u32 hcca[64] __attribute__((aligned(256)));
/* control ED + TDs (16B aligned) */
static u32 ctrl_ed[4] __attribute__((aligned(16)));
static u32 ctrl_tds[3][4] __attribute__((aligned(16)));
static u32 ctrl_dummy[4] __attribute__((aligned(16)));
static u8 setup_buf[8] __attribute__((aligned(16)));
static u8 data_buf[256] __attribute__((aligned(256)));
static u8 enum_buf[256] __attribute__((aligned(256)));

/* interrupt slots, one per root port */
static u32 int_ed[16][4] __attribute__((aligned(16)));
static u32 int_td[16][4] __attribute__((aligned(16)));
static u32 int_dummy[16][4] __attribute__((aligned(16)));
static u8  int_buf[16][64] __attribute__((aligned(16)));
static bool int_active[16], int_is_kbd[16];
static u16 int_mplen[16];
static u32 int_magic;             /* 0x0120 once state init has run */
static volatile u32 ohci_in_total;

static void int_state_init(void){
    ohci_in_total = 0;
    for(int i = 0; i < 16; i++){
        int_active[i] = false;
        int_is_kbd[i] = false;
        int_mplen[i] = 0;
    }
    int_magic = 0x0120u;
}

bool ohci_probe(device_t *d){
    return d && d->bus == DEV_BUS_PCI && d->class_code == 0x0c
        && d->subclass == 0x03 && d->prog_if == 0x10;
}

static void ohci_enum(u32 port, bool ls);
static void ohci_enum_addr(u32 port, u8 addr, bool ls, u32 depth);

/* Run one control transfer on endpoint 0 of `addr`.
 * Returns bytes actually transferred in the DATA stage, or -1. */
static int ctrl_xfer(u8 addr, u16 mp, bool ls, const u8 *setup,
                     void *data, u16 want){
    bool is_in = (setup[0] & 0x80) != 0;
    for(int i = 0; i < 8; i++) setup_buf[i] = setup[i];
    if(data && !is_in){
        const u8 *s8 = (const u8 *)data;
        for(u32 i = 0; i < want; i++) data_buf[i] = s8[i];
    }
    int n = 0;
    /* SETUP TD: toggle DATA0 */
    ctrl_tds[n][0] = ohci_td_dw0(0, 2);
    ctrl_tds[n][1] = (u32)(uptr)setup_buf;
    ctrl_tds[n][3] = (u32)(uptr)(setup_buf + 7);
    n++;
    if(want){
        ctrl_tds[n][0] = ohci_td_dw0(is_in ? 2 : 1, 3);   /* DATA1 */
        ctrl_tds[n][1] = (u32)(uptr)data_buf;
        ctrl_tds[n][3] = (u32)(uptr)(data_buf + want - 1);
        n++;
    }
    /* STATUS TD: opposite direction, DATA1, zero length */
    ctrl_tds[n][0] = ohci_td_dw0((want && is_in) ? 1 : 2, 3);
    ctrl_tds[n][1] = 0;
    ctrl_tds[n][3] = 0;
    int last = n;
    n++;
    for(int i = 0; i < 4; i++) ctrl_dummy[i] = 0;
    for(int i = 0; i < n; i++)
        ctrl_tds[i][2] = (i + 1 < n) ? (u32)(uptr)ctrl_tds[i + 1]
                                     : (u32)(uptr)ctrl_dummy;

    ctrl_ed[0] = ohci_ed_dw0(addr, 0, 0, ls, mp);
    ctrl_ed[1] = (u32)(uptr)ctrl_dummy;          /* TailP: dummy TD */
    ctrl_ed[2] = (u32)(uptr)ctrl_tds[0];         /* HeadP, not halted */
    ctrl_ed[3] = 0;                              /* NextED */
    W(HC_CTRLHEADED, (u32)(uptr)ctrl_ed);
    W(HC_CTRLCURRENTED, 0);
    W(HC_CMDSTATUS, CMD_CLF);
    u32 guard = 5000000;
    while(guard-- && !ohci_td_done(ctrl_tds[last][0])) spin(1);
    if(!ohci_td_done(ctrl_tds[last][0])) return -1;
    for(int i = 0; i < n; i++)
        if(ohci_td_cc(ctrl_tds[i][0]) != 0) return -1;
    int got = 0;
    if(want){
        u32 cbp = ctrl_tds[1][1];
        got = cbp ? (int)(cbp - (u32)(uptr)data_buf) : (int)want;
        if(got < 0) got = 0;
        if(got > (int)want) got = (int)want;
        if(is_in && data){
            u8 *d8 = (u8 *)data;
            for(int i = 0; i < got; i++) d8[i] = data_buf[i];
        }
    }
    return got;
}

static void int_rearm(u32 slot){
    u32 *ed = int_ed[slot];
    u32 *td = int_td[slot];
    u16 mp = int_mplen[slot];
    ed[0] |= (1u << 14);                          /* K: skip while editing */
    td[0] = ohci_td_dw0(2, 0);                    /* IN, toggle from ED carry */
    td[1] = (u32)(uptr)int_buf[slot];
    td[2] = (u32)(uptr)int_dummy[slot];
    td[3] = (u32)(uptr)(int_buf[slot] + mp - 1);
    for(int i = 0; i < 4; i++) int_dummy[slot][i] = 0;
    ed[1] = (u32)(uptr)int_dummy[slot];           /* TailP: dummy TD */
    ed[2] = (u32)(uptr)td;                        /* HeadP (carry in bit1 = 0) */
    ed[0] &= ~(1u << 14);
}

static void ohci_intr_setup(u32 port, u8 addr, bool ls, u8 ep,
                            u16 mp, bool is_kbd){
    if(int_magic != 0x0120u) int_state_init();
    if(port < 1 || port > 16) return;
    u32 slot = port - 1;
    if(mp == 0 || mp > 64) mp = 64;
    u32 *ed = int_ed[slot];
    ed[0] = ohci_ed_dw0(addr, ep & 0xfu, 2, ls, mp);
    ed[3] = 0;
    int_active[slot] = true;
    int_is_kbd[slot] = is_kbd;
    int_mplen[slot] = mp;
    int_rearm(slot);
    /* link at HCCA interrupt table[0] (1 ms); chain via NextED,
     * bounded walk of our own slots, never follow HC-written links */
    u32 head = hcca[0];
    ed[3] = head;
    hcca[0] = (u32)(uptr)ed;
    serial_text("[OHCI] intr armed port="); serial_hex32(port);
    serial_text(" ep="); serial_hex32(ep);
    serial_text(is_kbd ? " kbd\r\n" : " mouse\r\n");
}

void ohci_intr_poll(void){
    if(int_magic != 0x0120u) int_state_init();
    if(!present) return;
    if(R(HC_INTRSTATUS)) W(HC_INTRSTATUS, R(HC_INTRSTATUS));
    for(u32 slot = 0; slot < 16; slot++){
        if(!int_active[slot]) continue;
        u32 *td = int_td[slot];
        if(!ohci_td_done(td[0])) continue;
        u16 mp = int_mplen[slot];
        u32 cbp = td[1];
        u32 got = cbp ? (cbp - (u32)(uptr)int_buf[slot]) : mp;
        if(got > mp) got = 0;
        if(ohci_td_cc(td[0]) == 0 && got){
            if(ohci_in_total < 8){
                serial_text(int_is_kbd[slot] ? "[OHCI] rpt kbd\r\n"
                                             : "[OHCI] rpt mouse\r\n");
            }
            ohci_in_total++;
            if(int_is_kbd[slot]) input_keyboard(int_buf[slot], got);
            else input_mouse(int_buf[slot], got);
        }
        int_rearm(slot);
    }
}

static u8 ohci_next_addr;   /* downstream address allocator (s121) */

/* s121: hub downstream enumeration. Hub class requests over the
 * control list; each connected downstream port is powered, reset,
 * and enumerated recursively (depth <= 1: one hub tier). */
static void ohci_hub_downstream(u32 port, u8 hub_addr, bool hub_ls,
                                u16 hub_mp){
    u8 setup[8];
    ohci_setup(setup, 0xA0, OHCI_HUB_REQ_GET_DESC, 0x2900, 0, 9);
    if(ctrl_xfer(hub_addr, hub_mp, hub_ls, setup, enum_buf, 9) < 9){
        serial_text("[OHCI] hub: no hub desc\r\n"); return;
    }
    u8 nports = 0, ttt = 0; u16 pwr_ms = 0;
    if(!usb_hub_parse_desc(enum_buf, 9, &nports, &ttt, &pwr_ms)){
        serial_text("[OHCI] hub: bad hub desc\r\n"); return;
    }
    serial_text("[OHCI] hub ports="); serial_hex32(nports);
    serial_text("\r\n");
    u32 found = 0;
    for(u32 p = 1; p <= nports && p <= 15; p++){
        ohci_setup(setup, 0x23, OHCI_HUB_REQ_SET_FEATURE,
                   OHCI_HUB_FEAT_PORT_POWER, (u16)p, 0);
        ctrl_xfer(hub_addr, hub_mp, hub_ls, setup, 0, 0);
    }
    settle(pwr_ms ? pwr_ms : 20);
    for(u32 p = 1; p <= nports && p <= 15; p++){
        u8 st[4] = {0,0,0,0};
        ohci_setup(setup, 0xA3, OHCI_HUB_REQ_GET_PORT_ST, 0, (u16)p, 4);
        if(ctrl_xfer(hub_addr, hub_mp, hub_ls, setup, st, 4) < 4) continue;
        u16 status = (u16)st[0] | ((u16)st[1] << 8);
        if(!ohci_hub_port_connected(status)) continue;
        ohci_setup(setup, 0x23, OHCI_HUB_REQ_SET_FEATURE,
                   OHCI_HUB_FEAT_PORT_RESET, (u16)p, 0);
        ctrl_xfer(hub_addr, hub_mp, hub_ls, setup, 0, 0);
        settle(60);
        ohci_setup(setup, 0xA3, OHCI_HUB_REQ_GET_PORT_ST, 0, (u16)p, 4);
        if(ctrl_xfer(hub_addr, hub_mp, hub_ls, setup, st, 4) < 4) continue;
        status = (u16)st[0] | ((u16)st[1] << 8);
        ohci_setup(setup, 0x23, OHCI_HUB_REQ_CLEAR_FEATURE,
                   OHCI_HUB_FEAT_C_PORT_RESET, (u16)p, 0);
        ctrl_xfer(hub_addr, hub_mp, hub_ls, setup, 0, 0);
        ohci_setup(setup, 0x23, OHCI_HUB_REQ_CLEAR_FEATURE,
                   OHCI_HUB_FEAT_C_PORT_CONNECTION, (u16)p, 0);
        ctrl_xfer(hub_addr, hub_mp, hub_ls, setup, 0, 0);
        serial_text("[OHCI] hub port "); serial_hex32(p);
        serial_text(" status="); serial_hex32(status); serial_text("\r\n");
        if(!ohci_hub_port_enabled(status)) continue;
        if(!ohci_next_addr) ohci_next_addr = 16;
        u8 daddr = ohci_next_addr++;
        found++;
        ohci_enum_addr(port, daddr, ohci_hub_port_low_speed(status), 1);
    }
    serial_text("[OHCI] hub downstream ");
    serial_text(found ? "PASS count=" : "FAIL count=");
    serial_hex32(found); serial_text("\r\n");
}

/* ---- s122: bulk transfers + MSC BOT probe on the bulk list ---- */
static u32 bulk_ed[4] __attribute__((aligned(16)));
static u32 bulk_td[4] __attribute__((aligned(16)));
static u32 bulk_dummy[4] __attribute__((aligned(16)));
static u8 bulk_buf[512] __attribute__((aligned(512)));
static u8 bulk_cbw[31] __attribute__((aligned(16)));
static u8 bulk_csw[13] __attribute__((aligned(16)));
static u32 bulk_tgl_in, bulk_tgl_out;   /* toggles, reset per claim */

/* One bulk transfer (len <= 512, single TD; buffer page-contained by
 * alignment). Toggle is explicit in the TD (T=2 data0 / 3 data1) and
 * kept across transfers, flipping once per packet moved. */
static bool bulk_xfer(u8 addr, bool ls, u8 ep, u16 mps, bool in,
                      void *buf, u32 len, u32 *actual){
    if(len > 512 || !mps) return false;
    u32 *tgl = in ? &bulk_tgl_in : &bulk_tgl_out;
    /* s122: quiesce the bulk list while refilling ED/TD. Leaving
     * BLE+BLF set with the ED linked lets the HC service a
     * half-refilled ED/TD (duplicate CBW -> CSW status 1, or a TD
     * retired with CBP unmoved, observed both). */
    W(HC_CONTROL, R(HC_CONTROL) & ~CTL_BLE);
    settle(2);
    if(!in && len){ const u8 *s8 = (const u8 *)buf;
                    for(u32 i = 0; i < len; i++) bulk_buf[i] = s8[i]; }
    for(int i = 0; i < 4; i++) bulk_dummy[i] = 0;
    bulk_td[0] = ohci_td_dw0(in ? 2 : 1, *tgl ? 3 : 2);
    bulk_td[1] = len ? (u32)(uptr)bulk_buf : 0;          /* CBP */
    bulk_td[2] = (u32)(uptr)bulk_dummy;                  /* NextTD */
    bulk_td[3] = len ? (u32)(uptr)(bulk_buf + len - 1) : 0;  /* BE */
    bulk_ed[0] = ohci_ed_dw0(addr, ep & 0xfu, in ? 2 : 1, ls, mps);
    bulk_ed[1] = (u32)(uptr)bulk_dummy;                  /* TailP */
    bulk_ed[2] = (u32)(uptr)bulk_td | (*tgl << 1);       /* HeadP+carry */
    bulk_ed[3] = 0;                                      /* NextED */
    W(HC_BULKHEADED, (u32)(uptr)bulk_ed);
    W(HC_BULKCURRENTED, (u32)(uptr)bulk_ed);
    W(HC_CONTROL, R(HC_CONTROL) | CTL_BLE);
    W(HC_CMDSTATUS, CMD_BLF);
    u32 guard = 5000000;
    while(guard-- && !ohci_td_done(bulk_td[0])) spin(1);
    W(HC_CONTROL, R(HC_CONTROL) & ~CTL_BLE);
    if(!ohci_td_done(bulk_td[0]) || ohci_td_cc(bulk_td[0]) != 0){
        serial_text("[OHCI] bulk fail ep="); serial_hex32(ep);
        serial_text(in ? " in" : " out");
        serial_text(" cc="); serial_hex32(ohci_td_cc(bulk_td[0]));
        serial_text(" cbp="); serial_hex32(bulk_td[1]);
        serial_text(" headp="); serial_hex32(bulk_ed[2]);
        serial_text("\r\n");
        return false;
    }
    /* s122: completion writeback race observed (cc=0 with CBP still
     * at buffer start on a later transfer); re-read after a settle
     * before believing a zero-length result. */
    u32 cbp = bulk_td[1];
    if(len && cbp == (u32)(uptr)bulk_buf){
        spin(200000);
        cbp = bulk_td[1];
    }
    u32 got = cbp ? (cbp - (u32)(uptr)bulk_buf) : len;
    if(got > len) got = len;
    if(actual) *actual = got;
    *tgl = ohci_bulk_toggle_advance(*tgl, got, mps);
    if(in && buf && got){ u8 *d8 = (u8 *)buf;
                          for(u32 i = 0; i < got; i++) d8[i] = bulk_buf[i]; }
    return true;
}

static u32 bot_tag;
static bool ohci_bot(u8 addr, bool ls,
                     usb_endpoint_info_t *ein, usb_endpoint_info_t *eout,
                     const u8 *cdb, u8 cdb_len, void *data, u32 len,
                     bool in){
    u32 tag = ++bot_tag, act = 0;
    usb_bot_cbw(bulk_cbw, tag, len, in, cdb, cdb_len);
    if(!bulk_xfer(addr, ls, eout->address & 0xfu, eout->max_packet,
                  false, bulk_cbw, 31, &act) || act != 31){
        serial_text("[OHCI] bot cbw fail act="); serial_hex32(act);
        serial_text("\r\n"); return false;
    }
    if(len && !bulk_xfer(addr, ls, (in ? ein : eout)->address & 0xfu,
                         (in ? ein : eout)->max_packet, in, data, len, &act)){
        serial_text("[OHCI] bot data fail act="); serial_hex32(act);
        serial_text("\r\n"); return false;
    }
    if(len){
        serial_text("[OHCI] bot data act="); serial_hex32(act);
        serial_text(" b0="); serial_hex32(((const u8 *)data)[0]);
        serial_text("\r\n");
    }
    if(!bulk_xfer(addr, ls, ein->address & 0xfu, ein->max_packet,
                  true, bulk_csw, 13, &act) || act != 13){
        serial_text("[OHCI] bot csw fail act="); serial_hex32(act);
        serial_text("\r\n"); return false;
    }
    u32 residue = 0;
    u32 st = usb_bot_csw_status(bulk_csw, tag, &residue);
    if(st){
        serial_text("[OHCI] bot csw status="); serial_hex32(st);
        serial_text(" residue="); serial_hex32(residue);
        serial_text(" sig="); serial_hex32(bulk_csw[0]);
        serial_text("\r\n");
    }
    return st == 0;
}

/* BOT with check-condition recovery: REQUEST SENSE + one retry
 * (unit attention on first TUR is the observed case, s122). */
static bool ohci_bot_retry(u8 addr, bool ls,
                           usb_endpoint_info_t *ein,
                           usb_endpoint_info_t *eout,
                           const u8 *cdb, u8 cdb_len, void *data,
                           u32 len, bool in){
    if(ohci_bot(addr, ls, ein, eout, cdb, cdb_len, data, len, in))
        return true;
    static u8 sense[18] __attribute__((aligned(16)));
    const u8 c_sense[6] = {0x03,0,0,0,18,0};
    if(ohci_bot(addr, ls, ein, eout, c_sense, 6, sense, 18, true)){
        serial_text("[OHCI] sense key="); serial_hex32(sense[2] & 0xfu);
        serial_text(" asc="); serial_hex32(sense[12]);
        serial_text(" ascq="); serial_hex32(sense[13]);
        serial_text("\r\n");
    }
    return ohci_bot(addr, ls, ein, eout, cdb, cdb_len, data, len, in);
}

/* Claim probe for a BOT/SCSI device: INQUIRY, TUR, READ CAPACITY,
 * READ(10) LBA0. Prints PASS with sector count on success. */
static void ohci_msc_probe(u8 addr, bool ls,
                           usb_endpoint_info_t *ein,
                           usb_endpoint_info_t *eout){
    static u8 inq[36] __attribute__((aligned(16)));
    static u8 cap[8] __attribute__((aligned(16)));
    static u8 sec[512] __attribute__((aligned(512)));
    bulk_tgl_in = 0; bulk_tgl_out = 0; bot_tag = 0;
    const u8 c_inq[6] = {0x12,0,0,0,36,0};
    const u8 c_tur[6] = {0x00,0,0,0,0,0};
    const u8 c_cap[10] = {0x25,0,0,0,0,0,0,0,0,0};
    const u8 c_rd[10] = {0x28,0,0,0,0,0,0,0,1,0};
    bool ok = ohci_bot_retry(addr, ls, ein, eout, c_inq, 6, inq, 36, true)
           && ohci_bot_retry(addr, ls, ein, eout, c_tur, 6, 0, 0, false)
           && ohci_bot_retry(addr, ls, ein, eout, c_cap, 10, cap, 8, true);
    u32 last = ok ? (((u32)cap[0]<<24)|((u32)cap[1]<<16)
                     |((u32)cap[2]<<8)|cap[3]) : 0;
    u32 blksz = ok ? (((u32)cap[4]<<24)|((u32)cap[5]<<16)
                      |((u32)cap[6]<<8)|cap[7]) : 0;
    if(ok && blksz == 512)
        ok = ohci_bot_retry(addr, ls, ein, eout, c_rd, 10, sec, 512, true);
    serial_text("[OHCI] MSC ");
    if(ok){ serial_text("PASS sectors="); serial_hex32(last + 1); }
    else serial_text("FAIL");
    serial_text(" blksz="); serial_hex32(blksz); serial_text("\r\n");
}

static void ohci_enum(u32 port, bool ls){
    ohci_enum_addr(port, (u8)(port + 1), ls, 0);
}

static void ohci_enum_addr(u32 port, u8 addr, bool ls, u32 depth){
    static const u8 get_dev8[8]  = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x08, 0x00 };
    static const u8 get_dev18[8] = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x12, 0x00 };
    static const u8 get_cfg9[8]  = { 0x80, 0x06, 0x00, 0x02, 0x00, 0x00, 0x09, 0x00 };
    u16 mp0 = ls ? 8 : 64;
    if(ctrl_xfer(0, mp0, ls, get_dev8, enum_buf, 8) < 8){
        serial_text("[OHCI] enum: no dev desc\r\n"); return;
    }
    u16 mp = enum_buf[7] ? enum_buf[7] : mp0;
    u8 set_addr[8] = { 0x00, 0x05, addr, 0x00, 0x00, 0x00, 0x00, 0x00 };
    if(ctrl_xfer(0, mp, ls, set_addr, 0, 0) < 0){
        serial_text("[OHCI] enum: set_addr failed\r\n"); return;
    }
    settle(5);
    if(ctrl_xfer(addr, mp, ls, get_dev18, enum_buf, 18) < 18){
        serial_text("[OHCI] enum: desc18 failed\r\n"); return;
    }
    u16 vid = (u16)(enum_buf[8] | (enum_buf[9] << 8));
    u16 pid = (u16)(enum_buf[10] | (enum_buf[11] << 8));
    u8 cls = enum_buf[4];
    usb_interface_info_t iface; usb_hid_info_t hid;
    usb_endpoint_info_t ep; u32 ec = 0;
    bool hid_found = false;
    u16 cfg_total = 0;
    if(ctrl_xfer(addr, mp, ls, get_cfg9, enum_buf, 9) >= 9){
        u16 total = (u16)(enum_buf[2] | (enum_buf[3] << 8));
        u8 cfgval = enum_buf[5];
        if(total > 9 && total <= 256){
            u8 get_cfg_full[8] = { 0x80, 0x06, 0x00, 0x02, 0x00, 0x00,
                                   (u8)total, (u8)(total >> 8) };
            if(ctrl_xfer(addr, mp, ls, get_cfg_full, enum_buf, total) >= (int)total){
                hid_found = usb_parse_config(enum_buf, total, &iface, &hid, &ep, &ec);
                cfg_total = total;
            }
        }
        u8 set_cfg[8] = { 0x00, 0x09, cfgval, 0x00, 0x00, 0x00, 0x00, 0x00 };
        ctrl_xfer(addr, mp, ls, set_cfg, 0, 0);
    }
    if(hid_found && iface.class_code == 3
       && (iface.protocol == 1 || iface.protocol == 2)
       && (ep.attributes & 3) == 3){
        ohci_intr_setup(port, addr, ls, ep.address, ep.max_packet,
                        iface.protocol == 1);
    } else if(hid_found && iface.class_code == 3){
        serial_text("[OHCI] HID proto="); serial_hex32(iface.protocol);
        serial_text(" (not kbd/mouse, no intr ED)\r\n");
    }
    /* s122: BOT/SCSI mass storage claim over OHCI bulk */
    if(hid_found && iface.class_code == 8 && cfg_total){
        usb_endpoint_info_t ein, eout;
        if(usb_parse_bulk_eps(enum_buf, cfg_total, &ein, &eout))
            ohci_msc_probe(addr, ls, &ein, &eout);
        else serial_text("[OHCI] MSC FAIL no bulk eps\r\n");
    }
    if(depth == 0){
        dev_vid[port - 1] = vid; dev_pid[port - 1] = pid;
        dev_ok[port - 1] = true;
    }
    serial_text("[OHCI] port "); serial_hex32(port);
    serial_text(": enumerated vid="); serial_hex32(vid);
    serial_text(" pid="); serial_hex32(pid);
    serial_text(" class="); serial_hex32(cls); serial_text("\r\n");
    /* s121: hub class -> downstream enumeration (one tier) */
    if(depth == 0 && (cls == 9 || (hid_found && iface.class_code == 9)))
        ohci_hub_downstream(port, addr, ls, mp);
}

bool ohci_start(device_t *d){
    if(!ohci_probe(d) || !d->mmio_base) return false;
    u32 cmd = pcfg(d, 0x04);
    pcfgw(d, 0x04, (cmd & 0xffff0000u) | ((cmd & 0xffffu) | 0x6u));
    mmio = (volatile u8 *)(uptr)d->mmio_base;

    /* If firmware left it operational, take ownership via reset.
     * HCR: software reset, self-clearing (<=10 us). */
    W(HC_CMDSTATUS, CMD_HCR);
    { u32 guard = 1000000; while(guard-- && (R(HC_CMDSTATUS) & CMD_HCR)) spin(1); }
    if(R(HC_CMDSTATUS) & CMD_HCR){
        serial_text("[OHCI] reset stuck\r\n"); return false;
    }
    settle(1);
    for(int i = 0; i < 64; i++) hcca[i] = 0;
    W(HC_HCCA, (u32)(uptr)hcca);
    W(HC_CTRLHEADED, 0);
    W(HC_BULKHEADED, 0);
    W(HC_FMINTERVAL, ohci_fm_interval(false));
    W(HC_PERIODICSTART, 11999u * 9u / 10u);
    W(HC_LSTHRESHOLD, 0x628u);
    W(HC_INTRDISABLE, 0xffffffffu);       /* polled, no IRQs */
    W(HC_INTRSTATUS, 0xffffffffu);
    /* operational + control/periodic/bulk lists (s122 bulk) */
    W(HC_CONTROL, (2u << CTL_HCFS_SHIFT) | CTL_CLE | CTL_PLE | CTL_BLE);
    settle(2);

    u32 desca = R(HC_RHDESCA);
    nports = desca & 0xffu;
    if(nports > 16) nports = 16;
    u32 potpgt_ms = ((desca >> 24) & 0xffu) * 2u;
    present = true;
    serial_text("[OHCI] controller ok ports="); serial_hex32(nports);
    serial_text(" rev="); serial_hex32(R(0) & 0xffu); serial_text("\r\n");

    /* power every port (per-port switching if PSM, else global) */
    if(desca & (1u << 8)){
        for(u32 p = 1; p <= nports; p++) W(HC_RHPORT(p), PS_PPS);
    } else if(!(desca & (1u << 9))){
        W(HC_RHSTATUS, 1u << 16);         /* SetGlobalPower */
    }
    settle(potpgt_ms ? potpgt_ms : 20);
    for(u32 p = 1; p <= nports; p++){
        u32 v = R(HC_RHPORT(p));
        if(!(v & PS_CCS)) continue;
        W(HC_RHPORT(p), PS_CSC | PS_PESC | PS_PRSC);
        W(HC_RHPORT(p), PS_PRS);          /* set port reset */
        u32 guard = 2000000;
        while(guard-- && !(R(HC_RHPORT(p)) & PS_PRSC)) spin(1);
        W(HC_RHPORT(p), PS_PRSC);
        settle(10);
        v = R(HC_RHPORT(p));
        port_conn[p - 1] = true;
        bool ls = (v & PS_LSDA) != 0;
        serial_text("[OHCI] port "); serial_hex32(p);
        serial_text(ls ? ": low-speed device\r\n" : ": full-speed device\r\n");
        if(v & PS_PES) ohci_enum(p, ls);
        else serial_text("[OHCI] port not enabled after reset\r\n");
    }
    d->driver_data = (void *)1;
    return true;
}

void ohci_stop(device_t *d){
    (void)d;
    if(present){
        W(HC_CONTROL, (3u << CTL_HCFS_SHIFT));   /* suspend */
        present = false;
    }
}
driver_t ohci_driver = { "ohci", ohci_probe, ohci_start, ohci_stop };

bool ohci_present(void){ return present; }
u32 ohci_port_count(void){ return nports; }
