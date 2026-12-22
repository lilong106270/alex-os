#include "uhci.h"
#include "serial.h"
#include "usb_desc.h"    /* usb_parse_config (shared with EHCI, o139) */
#include "usb_input.h"   /* input_keyboard/input_mouse shared queue */

/* UHCI host controller driver (o140): PCI class 0C/03/00.
 *
 * I/O-space registers, a 1024-entry frame list, and QH/TD descriptor
 * chains in identity-mapped memory — the USB 1.1 counterpart of
 * ehci.c. Schedule shape: every frame entry points at a skeleton QH;
 * its head link leads the interrupt QH chain (one QH + one TD per
 * HID endpoint), and the control QH is the permanent chain tail.
 * QEMU traversal facts this relies on (hcd-uhci.c, read 2026-11-05):
 * TDs inside one queue are chained with the VF bit set or the HC
 * leaves the queue after the first TD (it still advances the QH
 * element link, so chains would finish one TD per frame); the HC
 * rewrites the QH element link as TDs complete, so re-arming an
 * interrupt endpoint must rewrite QH element + TD together (the
 * same dual-write rule as the EHCI overlay, o139).
 *
 * All waits are busy polls; start() runs from device_pci_scan inside
 * kernel_main, before the timer is up (ehci.c discipline). */

static inline void io_outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u32 io_inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline void io_outw(u16 p, u16 v){ __asm__ volatile("outw %0,%w1" :: "a"(v), "Nd"(p)); }
static inline u16 io_inw(u16 p){ u16 v; __asm__ volatile("inw %w1,%w0" : "=a"(v) : "Nd"(p)); return v; }
static u32 pcfg(device_t *d, u8 o){ u32 a = 0x80000000u | ((u32)d->pci_bus << 16) | ((u32)d->pci_dev << 11) | ((u32)d->pci_func << 8) | (o & 0xfcu); io_outl(0xcf8, a); return io_inl(0xcfc); }
static void pcfgw(device_t *d, u8 o, u32 v){ u32 a = 0x80000000u | ((u32)d->pci_bus << 16) | ((u32)d->pci_dev << 11) | ((u32)d->pci_func << 8) | (o & 0xfcu); io_outl(0xcf8, a); io_outl(0xcfc, v); }

static void spin(u32 n){ for(u32 i = 0; i < n; i++) __asm__ volatile("pause"); }
static void settle(u32 ms){ spin(ms * 200000u); }

/* register offsets from the I/O base (BAR4) */
#define REG_CMD     0x00   /* u16 */
#define REG_STS     0x02   /* u16 */
#define REG_INTR    0x04   /* u16 */
#define REG_FRNUM   0x06   /* u16 */
#define REG_FLBASE  0x08   /* u32 */
#define REG_PORTSC(n) (0x10 + ((n) - 1) * 2)   /* u16, n = 1..2 */

#define CMD_RS      (1u << 0)
#define CMD_HCRESET (1u << 1)
#define CMD_GRESET  (1u << 2)
#define CMD_CF      (1u << 6)
#define CMD_MAXP    (1u << 7)
#define STS_HALTED  (1u << 5)

/* TD control/status dword (QEMU uhci-regs.h + UHCI spec) */
#define TD_ACTIVE   (1u << 23)
#define TD_IOC      (1u << 24)
#define TD_LS       (1u << 26)
#define TD_SPD      (1u << 29)
#define TD_ERRMASK  ((1u << 17) | (1u << 18) | (1u << 20) \
                   | (1u << 21) | (1u << 22))   /* bitstuff, CRC/TO,
                                                   babble, data-buffer,
                                                   stalled (NAK bit19 is
                                                   a live status, not an
                                                   error at rest) */
#define PID_OUT     0xe1u
#define PID_IN      0x69u
#define PID_SETUP   0x2du

/* link pointer bits */
#define LINK_T      1u
#define LINK_QH     (1u << 1)
#define LINK_VF     (1u << 2)

#define NPORTS 2

static u16 iobase;
static bool present;
static bool claimed;               /* only the first UHCI is driven */
static bool port_conn[NPORTS];
static u8 root_addr[NPORTS];   /* s123: address per root port, 0=none */
static u32 hotplug_ctr;        /* s123: poll throttle, init in start */
static u16 dev_vid[NPORTS], dev_pid[NPORTS];
static bool dev_ok[NPORTS];

static u16 R16(u32 o){ return io_inw((u16)(iobase + o)); }
static void W16(u32 o, u16 v){ io_outw((u16)(iobase + o), v); }
static void W32(u32 o, u32 v){ io_outl((u16)(iobase + o), v); }

static u32 frame_list[1024] __attribute__((aligned(4096)));
static u32 skel_qh[4] __attribute__((aligned(16)));  /* [0] head, [1] element */
static u32 ctrl_qh[4] __attribute__((aligned(16)));

bool uhci_probe(device_t *d){
    return d && d->bus == DEV_BUS_PCI && d->class_code == 0x0c
        && d->subclass == 0x03 && d->prog_if == 0x00;
}

static void uhci_enum_dev(u8 addr, bool ls, u32 tag, u8 hub_parent);
static void uhci_root_attach(u32 p);   /* s123: reset+enumerate root port */
static void hub_on_change(u8 hub_addr, const u8 *bm, u32 got);

/* ---- control transfers ---- */

#define CTRL_MAX_TD 40             /* SETUP + data (256B / 8B) + STATUS */
static u32 tds[CTRL_MAX_TD][4] __attribute__((aligned(16)));
static u8 setup_buf[8] __attribute__((aligned(16)));
static u8 data_buf[256] __attribute__((aligned(16)));

static void td_fill(u32 idx, u32 link, u8 pid, u8 addr, u8 ep, u32 toggle,
                    bool ls, bool spd, bool ioc, void *buf, u32 len){
    u32 *td = tds[idx];
    td[0] = link;
    td[1] = TD_ACTIVE | (3u << 27)             /* CERR = 3 */
          | (ls ? TD_LS : 0) | (spd ? TD_SPD : 0) | (ioc ? TD_IOC : 0);
    /* Maximum Length: len-1, with 0x7FF encoding a zero-length packet */
    u32 ml = len ? (len - 1) : 0x7ffu;
    td[2] = (u32)pid | ((u32)addr << 8) | ((u32)ep << 15)
          | (toggle << 19) | (ml << 21);
    td[3] = (u32)(uptr)buf;
}

/* One control transfer on EP0 of `addr` (packet size `mp`, low-speed
 * flag `ls`). Returns data-stage bytes or -1. */
static int ctrl_xfer(u8 addr, u16 mp, bool ls, const u8 *setup,
                     void *data, u16 want){
    bool is_in = (setup[0] & 0x80) != 0;
    for(int i = 0; i < 8; i++) setup_buf[i] = setup[i];
    if(data && !is_in){ const u8 *s8 = (const u8 *)data;
        for(u32 i = 0; i < want; i++) data_buf[i] = s8[i]; }
    int n = 0;
    td_fill(n, 0, PID_SETUP, addr, 0, 0, ls, false, false, setup_buf, 8);
    n++;
    u32 tog = 1;
    u32 off = 0;
    int first_data = n;
    while(want && off < want){
        u32 chunk = want - off; if(chunk > mp) chunk = mp;
        td_fill(n, 0, is_in ? PID_IN : PID_OUT, addr, 0, tog, ls,
                is_in, false, data_buf + off, chunk);
        tog ^= 1; off += chunk; n++;
        if(n >= CTRL_MAX_TD - 1) return -1;
    }
    int last = n;
    td_fill(n, LINK_T, (want && is_in) ? PID_OUT : PID_IN, addr, 0, 1,
            ls, false, true, data_buf, 0);
    n++;
    /* chain: every intra-queue TD link carries VF (see file header) */
    for(int i = 0; i < n - 1; i++)
        tds[i][0] = ((u32)(uptr)tds[i + 1]) | LINK_VF;
    tds[n - 1][0] = LINK_T;

    ctrl_qh[1] = (u32)(uptr)tds[0];            /* element -> first TD */
    u32 guard = 5000000;
    while(guard-- && (tds[last][1] & TD_ACTIVE)) spin(1);
    ctrl_qh[1] = LINK_T;
    if(tds[last][1] & TD_ACTIVE) return -1;
    for(int i = 0; i < n; i++)
        if(tds[i][1] & TD_ERRMASK) return -1;
    int got = 0;
    if(want && is_in){
        for(int i = first_data; i < last; i++){
            u32 al = tds[i][1] & 0x7ffu;
            got += (al == 0x7ffu) ? 0 : (int)al + 1;
        }
        if(data){ u8 *d8 = (u8 *)data;
            for(int i = 0; i < got; i++) d8[i] = data_buf[i]; }
    }
    return want ? got : 0;
}

/* ---- interrupt transfers ---- */

/* One slot per port is all the root hub can grow, but keep the EHCI
 * headroom: slots are indexed by port-1 and capped at 16. QH/TD
 * arrays use 16-byte units (4 dwords) so every element is naturally
 * 16-byte aligned (the o139 stride lesson: element size must be a
 * multiple of the alignment the hardware masks to). */
static u32 int_qh[16][4] __attribute__((aligned(16)));
static u32 int_td[16][4] __attribute__((aligned(16)));
static u8  int_buf[16][64] __attribute__((aligned(16)));
static bool int_active[16], int_is_kbd[16], int_ls[16];
static u8  int_kind[16];   /* o141: 0 mouse, 1 kbd, 2 hub */
static u16 int_mplen[16];
static u8  int_addr[16], int_ep[16], int_tog[16];
static u32 int_tail;               /* phys ptr of last int QH, 0 = none */
static volatile u32 uhci_in_total; /* s122 diag: harvested reports */
static u32 int_magic;              /* 0xE140 once initialised */

/* bss is not zeroed by this boot chain (o139): initialise on first
 * use behind a magic cookie, never trust static initial values. */
static void int_state_init(void){
    int_tail = 0;
    uhci_in_total = 0;
    for(int i = 0; i < 16; i++){
        int_active[i] = false; int_is_kbd[i] = false; int_ls[i] = false;
        int_mplen[i] = 0; int_addr[i] = 0; int_ep[i] = 0; int_tog[i] = 0; int_kind[i] = 0;
    }
    int_magic = 0xE140u;
}

static void int_rearm(u32 slot){
    u32 *td = int_td[slot];
    u16 mp = int_mplen[slot];
    td[0] = LINK_T;
    td[1] = TD_ACTIVE | (3u << 27) | (int_ls[slot] ? TD_LS : 0) | TD_IOC;
    td[2] = PID_IN | ((u32)int_addr[slot] << 8)
          | ((u32)int_ep[slot] << 15) | ((u32)int_tog[slot] << 19)
          | (((u32)mp - 1) << 21);
    td[3] = (u32)(uptr)int_buf[slot];
    int_qh[slot][1] = (u32)(uptr)td;   /* HC advanced el_link: reset it */
}

static void int_link(u32 slot){
    u32 *qh = int_qh[slot];
    qh[0] = ((u32)(uptr)ctrl_qh) | LINK_QH;      /* tail -> ctrl QH */
    /* qh[1] (element) is owned by int_rearm: writing LINK_T here
     * after int_rearm() in uhci_intr_setup wiped the element the
     * caller just armed — the HC saw an empty QH forever and the
     * interrupt TD never executed (o140 first runs: element read
     * back as T, TD ctrl pristine, no NAK). Do not touch it. */
    if(!int_tail){
        skel_qh[0] = ((u32)(uptr)qh) | LINK_QH;  /* chain head */
    } else {
        ((u32 *)(uptr)int_tail)[0] = ((u32)(uptr)qh) | LINK_QH;
    }
    int_tail = (u32)(uptr)qh;
}

static void uhci_intr_setup(u32 port, u8 addr, bool ls, u8 ep, u16 mp,
                            u8 kind){
    if(int_magic != 0xE140u) int_state_init();
    u32 slot = 16;
    for(u32 i = 0; i < 16; i++) if(!int_active[i]){ slot = i; break; }
    if(slot >= 16) return;
    if(mp == 0 || mp > 64) mp = 64;
    int_addr[slot] = addr; int_ep[slot] = (u8)(ep & 0xf);
    int_ls[slot] = ls; int_mplen[slot] = mp; int_tog[slot] = 0;
    int_is_kbd[slot] = (kind == 1);
    int_kind[slot] = kind;
    int_active[slot] = true;
    int_rearm(slot);
    int_link(slot);
    serial_text("[UHCI] intr armed port="); serial_hex32(port);
    serial_text(" ep="); serial_hex32(ep);
    serial_text(" ls="); serial_hex32(ls ? 1 : 0);
    serial_text(kind == 2 ? " hub\r\n" : kind == 1 ? " kbd\r\n" : " mouse\r\n");
}

/* Poll completed interrupt TDs into the shared input queue. Called
 * from drain() and from the SEAT_POLL consumer (o138 rule). */
void uhci_intr_poll(void){
    if(int_magic != 0xE140u) int_state_init();
    if(!present) return;
    for(u32 slot = 0; slot < 16; slot++){
        if(!int_active[slot]) continue;
        u32 st = int_td[slot][1];
        if(st & TD_ACTIVE) continue;
        if(st & TD_ERRMASK){
            serial_text("[UHCI] intr error port=");
            serial_hex32(slot + 1); serial_text("\r\n");
            int_rearm(slot);
            continue;
        }
        u32 al = st & 0x7ffu;
        u32 got = (al == 0x7ffu) ? 0 : al + 1;
        if(got){
            if(int_kind[slot] != 2 && uhci_in_total < 8)
                serial_text(int_is_kbd[slot] ? "[UHCI] rpt kbd\r\n"
                                             : "[UHCI] rpt mouse\r\n");
            if(int_kind[slot] != 2) uhci_in_total++;
            if(int_kind[slot] == 2) hub_on_change(int_addr[slot], int_buf[slot], got);
            else if(int_is_kbd[slot]) input_keyboard(int_buf[slot], got);
            else input_mouse(int_buf[slot], got);
            int_tog[slot] ^= 1;        /* toggle advances on success */
        }
        int_rearm(slot);
    }
    /* s123 companion hotplug: an EHCI PORT_OWNER handoff (or a
     * physical plug) can present a root-port device after
     * uhci_start already ran. Scan throttled (PORTSC is I/O space);
     * enumerate new connections, retire vanished ones. */
    if((++hotplug_ctr & 511u) != 0) return;
    for(u32 p = 1; p <= NPORTS; p++){
        u16 v = R16(REG_PORTSC(p));
        bool ccs = (v & 1u) != 0;
        if(ccs && !port_conn[p - 1]){
            serial_text("[UHCI] hotplug port "); serial_hex32(p);
            serial_text("\r\n");
            uhci_root_attach(p);
        } else if(!ccs && port_conn[p - 1]){
            port_conn[p - 1] = false;
            dev_ok[p - 1] = false;
            serial_text("[UHCI] disconnect port "); serial_hex32(p);
            serial_text("\r\n");
            for(u32 slot = 0; slot < 16; slot++)
                if(int_active[slot] && root_addr[p - 1]
                   && int_addr[slot] == root_addr[p - 1]){
                    int_active[slot] = false;
                    int_qh[slot][1] = LINK_T;
                    int_td[slot][1] = 0;
                }
            root_addr[p - 1] = 0;
            W16(REG_PORTSC(p), (u16)(v | (1u << 1) | (1u << 3)));
        }
    }
}

/* ---- enumeration ---- */

static u8 enum_buf[256] __attribute__((aligned(16)));

/* Per-bus address allocator (o141): root ports and hub downstream
 * ports share one address space per controller. Initialised in
 * uhci_start before the first enumeration (bss is not zeroed). */
static u8 addr_used[128];
static u8 addr_alloc(void){
    for(u32 a = 2; a < 128; a++)
        if(!addr_used[a]){ addr_used[a] = 1; return (u8)a; }
    return 0;
}

/* Result of the most recent uhci_enum_dev, for class dispatch. */
static struct { bool ok, parsed; u16 vid, pid, mp0; u8 cls;
                usb_interface_info_t iface; usb_endpoint_info_t ep; } eres;
static u16 last_cfg_total;

static void hub_init(u8 addr, u16 mp, bool ls);
static void ftdi_init(u8 addr, bool ls);

/* Enumerate the device that currently answers at address 0 (just
 * reset by the caller: root PORTSC or a hub port reset) and now
 * becomes `addr`. `tag` is the port number printed (root port or
 * hub port); `hub_parent` is the hub address, 0 for root ports. */
static void uhci_enum_dev(u8 addr, bool ls, u32 tag, u8 hub_parent){
    static const u8 get_dev8[8]  = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x08, 0x00 };
    static const u8 get_dev18[8] = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x12, 0x00 };
    static const u8 get_cfg9[8]  = { 0x80, 0x06, 0x00, 0x02, 0x00, 0x00, 0x09, 0x00 };
    eres.ok = false; eres.parsed = false; last_cfg_total = 0;
    if(ctrl_xfer(0, 64, ls, get_dev8, enum_buf, 8) < 8){ serial_text("[UHCI] enum: no dev desc\r\n"); return; }
    u16 mp = enum_buf[7] ? enum_buf[7] : 64;
    u8 set_addr[8] = { 0x00, 0x05, addr, 0x00, 0x00, 0x00, 0x00, 0x00 };
    if(ctrl_xfer(0, mp, ls, set_addr, 0, 0) < 0){ serial_text("[UHCI] enum: set_addr failed\r\n"); return; }
    settle(5);
    if(ctrl_xfer(addr, mp, ls, get_dev18, enum_buf, 18) < 18){ serial_text("[UHCI] enum: desc18 failed\r\n"); return; }
    u16 vid = (u16)(enum_buf[8] | (enum_buf[9] << 8));
    u16 pid = (u16)(enum_buf[10] | (enum_buf[11] << 8));
    u8 cls = enum_buf[4];
    usb_interface_info_t iface; usb_hid_info_t hid;
    usb_endpoint_info_t ep; u32 ec = 0;
    bool parsed = false;
    if(ctrl_xfer(addr, mp, ls, get_cfg9, enum_buf, 9) >= 9){
        u16 total = (u16)(enum_buf[2] | (enum_buf[3] << 8));
        u8 cfgval = enum_buf[5];
        if(total > 9 && total <= 256){
            u8 get_cfg_full[8] = { 0x80, 0x06, 0x00, 0x02, 0x00, 0x00,
                                   (u8)total, (u8)(total >> 8) };
            if(ctrl_xfer(addr, mp, ls, get_cfg_full, enum_buf, total) >= (int)total){
                parsed = usb_parse_config(enum_buf, total, &iface, &hid, &ep, &ec);
                if(parsed) last_cfg_total = total;
            }
        }
        u8 set_cfg[8] = { 0x00, 0x09, cfgval, 0x00, 0x00, 0x00, 0x00, 0x00 };
        ctrl_xfer(addr, mp, ls, set_cfg, 0, 0);
    }
    eres.ok = true; eres.parsed = parsed; eres.vid = vid; eres.pid = pid;
    eres.mp0 = mp; eres.cls = cls;
    if(parsed){ eres.iface = iface; eres.ep = ep; }
    if(parsed && iface.class_code == 3
       && (iface.protocol == 1 || iface.protocol == 2)
       && (ep.attributes & 3) == 3){
        uhci_intr_setup(tag, addr, ls, ep.address, ep.max_packet,
                        iface.protocol == 1 ? 1 : 0);
    } else if(parsed && iface.class_code == 3){
        serial_text("[UHCI] HID proto="); serial_hex32(iface.protocol);
        serial_text(" (not kbd/mouse, no intr QH)\r\n");
    }
    if(!hub_parent && (cls == 9 || (parsed && iface.class_code == 9)))
        hub_init(addr, mp, ls);
    else if(hub_parent && (cls == 9 || (parsed && iface.class_code == 9)))
        serial_text("[UHCI] nested hub (not expanded, one level only)\r\n");
    if(vid == 0x0403 && pid == 0x6001) ftdi_init(addr, ls);
    if(!hub_parent && tag >= 1 && tag <= NPORTS){
        dev_vid[tag - 1] = vid; dev_pid[tag - 1] = pid; dev_ok[tag - 1] = true;
    }
    serial_text(hub_parent ? "[UHCI] hub port " : "[UHCI] port ");
    serial_hex32(tag);
    serial_text(": enumerated vid="); serial_hex32(vid);
    serial_text(" pid="); serial_hex32(pid);
    serial_text(" class="); serial_hex32(cls); serial_text("\r\n");
}


/* ---- USB hub (class 09), one level (o141) ---- */

#define HUB_MAX 4
static struct { u8 addr; u16 mp; bool ls; u8 nports; } hubs[HUB_MAX];
static int hub_count;              /* initialised in uhci_start */
static u8 hub_buf[64] __attribute__((aligned(16)));

#define HUB_PORT_POWER 8
#define HUB_PORT_RESET 4
#define HUB_C_CONNECTION 16
#define HUB_C_ENABLE 17
#define HUB_C_SUSPEND 18
#define HUB_C_OVERCURRENT 19
#define HUB_C_RESET 20

static int hub_get_status(u8 addr, u16 mp, bool ls, u32 port,
                          u16 *st, u16 *chg){
    u8 setup[8] = { 0xa3, 0x00, 0, 0, (u8)port, 0, 4, 0 };
    if(ctrl_xfer(addr, mp, ls, setup, hub_buf, 4) < 4) return -1;
    *st = (u16)(hub_buf[0] | (hub_buf[1] << 8));
    *chg = (u16)(hub_buf[2] | (hub_buf[3] << 8));
    return 0;
}

static void hub_feature(u8 addr, u16 mp, bool ls, u32 port, u16 feat,
                        bool set){
    u8 setup[8] = { 0x23, (u8)(set ? 0x03 : 0x01), (u8)feat,
                    (u8)(feat >> 8), (u8)port, 0, 0, 0 };
    ctrl_xfer(addr, mp, ls, setup, 0, 0);
}

/* Power-on/reset/enumerate whatever sits on hub port `port`. */
static void hub_port_attach(int hi, u32 port){
    u8 addr = hubs[hi].addr; u16 mp = hubs[hi].mp; bool ls = hubs[hi].ls;
    u16 st, chg;
    if(hub_get_status(addr, mp, ls, port, &st, &chg) < 0) return;
    if(!uhci_hub_port_connected(st)) return;     /* nothing connected */
    hub_feature(addr, mp, ls, port, HUB_C_CONNECTION, false);
    hub_feature(addr, mp, ls, port, HUB_PORT_RESET, true);
    u32 guard = 200;
    while(guard--){
        if(hub_get_status(addr, mp, ls, port, &st, &chg) < 0) break;
        if((chg & 0x10) || (!(st & 0x10) && (st & 2))) break;
        settle(2);
    }
    hub_feature(addr, mp, ls, port, HUB_C_RESET, false);
    hub_feature(addr, mp, ls, port, HUB_C_ENABLE, false);
    if(hub_get_status(addr, mp, ls, port, &st, &chg) < 0) return;
    if(!uhci_hub_port_enabled(st)){
        serial_text("[UHCI] hub port "); serial_hex32(port);
        serial_text(": reset but not enabled\r\n");
        return;
    }
    bool dls = uhci_hub_port_low_speed(st);      /* bit9: low-speed */
    u8 na = addr_alloc();
    if(!na) return;
    uhci_enum_dev(na, dls, port, addr);
}

/* Hub change-endpoint harvest: re-scan the ports the bitmap names. */
static void hub_on_change(u8 haddr, const u8 *bm, u32 got){
    int hi = -1;
    for(int i = 0; i < hub_count; i++)
        if(hubs[i].addr == haddr) hi = i;
    if(hi < 0) return;
    for(u32 byte = 0; byte < got; byte++)
        for(u32 bit = 0; bit < 8; bit++){
            if(!(bm[byte] & (1u << bit))) continue;
            u32 port = byte * 8 + bit;   /* byte0 bit0 = hub itself */
            if(port == 0 || port > hubs[hi].nports) continue;
            u16 st, chg;
            if(hub_get_status(haddr, hubs[hi].mp, hubs[hi].ls,
                              port, &st, &chg) < 0) continue;
            /* Clear every pending change bit, not just connection:
               an uncleared C_PORT_ENABLE makes the hub re-report the
               same bitmap forever and floods the change endpoint. */
            if(chg & 0x02) hub_feature(haddr, hubs[hi].mp, hubs[hi].ls,
                                       port, HUB_C_ENABLE, false);
            if(chg & 0x04) hub_feature(haddr, hubs[hi].mp, hubs[hi].ls,
                                       port, HUB_C_SUSPEND, false);
            if(chg & 0x08) hub_feature(haddr, hubs[hi].mp, hubs[hi].ls,
                                       port, HUB_C_OVERCURRENT, false);
            if(chg & 0x10) hub_feature(haddr, hubs[hi].mp, hubs[hi].ls,
                                       port, HUB_C_RESET, false);
            if(chg & 1){
                hub_feature(haddr, hubs[hi].mp, hubs[hi].ls, port,
                            HUB_C_CONNECTION, false);
                if(st & 1) hub_port_attach(hi, port);
                else {
                    serial_text("[UHCI] hub port "); serial_hex32(port);
                    serial_text(": disconnected\r\n");
                }
            }
        }
}

static void hub_init(u8 addr, u16 mp, bool ls){
    if(hub_count >= HUB_MAX) return;
    u8 setup[8] = { 0xa0, 0x06, 0x00, 0x29, 0, 0, 8, 0 };
    /* Staged read: first mp0 bytes (the descriptor length is byte 0),
       then exactly that many. Exact-length control reads only - a
       short data stage leaves QEMU's UHCI status stage uncompleted. */
    if(ctrl_xfer(addr, mp, ls, setup, hub_buf, 8) < 3){
        serial_text("[UHCI] hub: no hub desc\r\n");
        return;
    }
    int blen = hub_buf[0];
    if(blen > 8){
        if(blen > 16) blen = 16;
        u8 setup2[8] = { 0xa0, 0x06, 0x00, 0x29, 0, 0, (u8)blen, 0 };
        if(ctrl_xfer(addr, mp, ls, setup2, hub_buf, blen) < 3){
            serial_text("[UHCI] hub: no hub desc (full)\r\n");
            return;
        }
    }
    int hi = hub_count++;
    hubs[hi].addr = addr; hubs[hi].mp = mp; hubs[hi].ls = ls;
    hubs[hi].nports = hub_buf[2];
    serial_text("[UHCI] hub ports="); serial_hex32(hubs[hi].nports);
    serial_text("\r\n");
    for(u32 p = 1; p <= hubs[hi].nports; p++)
        hub_feature(addr, mp, ls, p, HUB_PORT_POWER, true);
    settle(20);
    for(u32 p = 1; p <= hubs[hi].nports; p++) hub_port_attach(hi, p);
    /* the hub's own interrupt endpoint reports port changes */
    if(eres.parsed && (eres.ep.attributes & 3) == 3)
        uhci_intr_setup(addr, addr, ls, eres.ep.address,
                        eres.ep.max_packet, 2);
}

/* ---- bulk transfers + FTDI USB serial (o141) ----
 *
 * QEMU's usb-serial is an FTDI FT232 clone (0403:6001), not
 * CDC-ACM (QEMU ships no ACM device): vendor control requests,
 * bulk IN packets carry a 2-byte status header. The bulk machine
 * itself is class-agnostic: one persistent IN TD on its own QH
 * (harvested by uhci_bulk_poll) and synchronous OUT transfers on
 * a second QH, chained ctrl -> bulk_in -> bulk_out. */

static u32 bulk_in_qh[4] __attribute__((aligned(16)));
static u32 bulk_out_qh[4] __attribute__((aligned(16)));
static u32 bulk_td[4] __attribute__((aligned(16)));
static u8 bulk_buf[66] __attribute__((aligned(16)));
static bool ser_active;              /* initialised in uhci_start */
static u8 ser_addr, ser_ep_in, ser_ep_out;
static u16 ser_mp;
static bool ser_ls;
static u8 ser_tog_in, ser_tog_out;

static void ser_arm_in(void){
    bulk_td[0] = LINK_T;
    bulk_td[1] = TD_ACTIVE | (3u << 27) | (ser_ls ? TD_LS : 0) | TD_IOC;
    bulk_td[2] = PID_IN | ((u32)ser_addr << 8) | ((u32)ser_ep_in << 15)
               | ((u32)ser_tog_in << 19) | (((u32)ser_mp - 1) << 21);
    bulk_td[3] = (u32)(uptr)bulk_buf;
    bulk_in_qh[1] = (u32)(uptr)bulk_td;   /* HC advanced it: dual write */
}

void uhci_bulk_poll(void){
    if(!ser_active) return;
    u32 st = bulk_td[1];
    if(st & TD_ACTIVE) return;
    if(st & TD_ERRMASK){ ser_arm_in(); return; }
    u32 al = st & 0x7ffu;
    u32 got = (al == 0x7ffu) ? 0 : al + 1;
    if(got >= 2) ser_tog_in ^= 1;         /* every real packet toggles */
    if(got > 2){
        serial_text("[SER] rx ");
        for(u32 i = 2; i < got; i++){
            u8 c = bulk_buf[i];
            char out[2] = { (c >= 32 && c < 127) ? (char)c : '.', 0 };
            serial_text(out);
        }
        serial_text("\r\n");
    }
    ser_arm_in();
}

static int bulk_out_xfer(const u8 *data, u32 len){
    if(len > 256) return -1;
    for(u32 i = 0; i < len; i++) data_buf[i] = data[i];
    u32 n = 0, off = 0, tog = ser_tog_out;
    while(off < len){
        u32 chunk = len - off; if(chunk > ser_mp) chunk = ser_mp;
        td_fill(n, 0, PID_OUT, ser_addr, ser_ep_out, tog, ser_ls,
                false, false, data_buf + off, chunk);
        tog ^= 1; off += chunk; n++;
        if(n >= CTRL_MAX_TD) return -1;
    }
    if(n == 0){
        td_fill(n, LINK_T, PID_OUT, ser_addr, ser_ep_out, tog, ser_ls,
                false, true, data_buf, 0);
        n = 1;
    }
    for(u32 i = 0; i + 1 < n; i++)
        tds[i][0] = ((u32)(uptr)tds[i + 1]) | LINK_VF;
    tds[n - 1][0] = LINK_T;
    tds[n - 1][1] |= TD_IOC;
    bulk_out_qh[1] = (u32)(uptr)tds[0];
    u32 guard = 5000000;
    while(guard-- && (tds[n - 1][1] & TD_ACTIVE)) spin(1);
    bulk_out_qh[1] = LINK_T;
    if(tds[n - 1][1] & TD_ACTIVE) return -1;
    for(u32 i = 0; i < n; i++)
        if(tds[i][1] & TD_ERRMASK) return -1;
    ser_tog_out = (u8)tog;
    return (int)len;
}

static void ftdi_init(u8 addr, bool ls){
    usb_endpoint_info_t ein, eout;
    if(!last_cfg_total
       || !usb_parse_bulk_eps(enum_buf, last_cfg_total, &ein, &eout)){
        serial_text("[SER] ftdi: no bulk eps\r\n");
        return;
    }
    ser_addr = addr; ser_ls = ls;
    ser_ep_in = (u8)(ein.address & 0xf);
    ser_ep_out = (u8)(eout.address & 0xf);
    ser_mp = ein.max_packet ? ein.max_packet : 64;
    static const u8 ftdi_reset[8] = { 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    static const u8 ftdi_baud[8]  = { 0x40, 0x03, 0x38, 0x41, 0x00, 0x00, 0x00, 0x00 };
    static const u8 ftdi_data[8]  = { 0x40, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00 };
    ctrl_xfer(addr, eres.mp0, ls, ftdi_reset, 0, 0);
    ctrl_xfer(addr, eres.mp0, ls, ftdi_baud, 0, 0);
    ctrl_xfer(addr, eres.mp0, ls, ftdi_data, 0, 0);
    ser_tog_in = 0; ser_tog_out = 0;
    ser_active = true;
    ser_arm_in();
    serial_text("[SER] ftdi ready addr="); serial_hex32(addr);
    serial_text("\r\n");
    static const u8 hello[] = "HELLO-HOST\n";
    bulk_out_xfer(hello, 11);
}

/* ---- controller bring-up ---- */

bool uhci_start(device_t *d){
    if(!uhci_probe(d) || claimed) return false;
    claimed = true;
    /* o141 state (bss is not zeroed: initialise before first use) */
    for(int i = 0; i < 128; i++) addr_used[i] = 0;
    hub_count = 0;
    ser_active = false;
    hotplug_ctr = 0;
    for(int i = 0; i < NPORTS; i++){
        port_conn[i] = false; root_addr[i] = 0; dev_ok[i] = false;
    }
    /* PCI command: I/O space + bus master on */
    u32 cmd = pcfg(d, 0x04);
    pcfgw(d, 0x04, (cmd & 0xffff0000u) | ((cmd & 0xffffu) | 0x5u));
    /* Legacy support off (LEGSUP 0xC0 low word = 0x2000, Linux
     * uhci-hcd takeover value); keep the high word untouched. */
    u32 leg = pcfg(d, 0xc0);
    pcfgw(d, 0xc0, (leg & 0xffff0000u) | 0x2000u);

    iobase = (u16)(pcfg(d, 0x20) & ~0x3u);     /* BAR4: I/O base */
    if(!iobase) return false;

    /* global reset (bus-wide) then host-controller reset */
    W16(REG_CMD, CMD_GRESET); settle(15);
    W16(REG_CMD, CMD_HCRESET);
    { u32 guard = 1000000; while(guard-- && (R16(REG_CMD) & CMD_HCRESET)) spin(1); }
    if(R16(REG_CMD) & CMD_HCRESET){ serial_text("[UHCI] reset stuck\r\n"); return false; }

    /* schedule: skeleton QH -> (interrupt chain) -> control QH
     * -> bulk IN QH -> bulk OUT QH (o141) */
    for(int i = 0; i < 4; i++){
        skel_qh[i] = 0; ctrl_qh[i] = 0;
        bulk_in_qh[i] = 0; bulk_out_qh[i] = 0;
    }
    skel_qh[0] = ((u32)(uptr)ctrl_qh) | LINK_QH;
    skel_qh[1] = LINK_T;
    ctrl_qh[0] = ((u32)(uptr)bulk_in_qh) | LINK_QH;
    ctrl_qh[1] = LINK_T;
    bulk_in_qh[0] = ((u32)(uptr)bulk_out_qh) | LINK_QH;
    bulk_in_qh[1] = LINK_T;
    bulk_out_qh[0] = LINK_T;
    bulk_out_qh[1] = LINK_T;
    for(u32 i = 0; i < 1024; i++)
        frame_list[i] = ((u32)(uptr)skel_qh) | LINK_QH;
    W32(REG_FLBASE, (u32)(uptr)frame_list);
    W16(REG_FRNUM, 0);
    W16(REG_INTR, 0);                          /* polled, no IRQs */
    W16(REG_CMD, CMD_RS | CMD_CF | CMD_MAXP);
    { u32 guard = 1000000; while(guard-- && (R16(REG_STS) & STS_HALTED)) spin(1); }
    if(R16(REG_STS) & STS_HALTED){ serial_text("[UHCI] no run\r\n"); return false; }

    present = true;
    serial_text("[UHCI] controller ok ports="); serial_hex32(NPORTS);
    serial_text("\r\n");

    for(u32 p = 1; p <= NPORTS; p++)
        if(R16(REG_PORTSC(p)) & 1u) uhci_root_attach(p);
    d->driver_data = (void *)1;
    return true;
}

/* s123: reset + enumerate whatever sits on root port p. Shared by
 * uhci_start and the companion hotplug scan in uhci_intr_poll. */
static void uhci_root_attach(u32 p){
    u16 v = R16(REG_PORTSC(p));
    if(!(v & 1u)) return;                      /* CCS: no device */
    /* port reset: >=50 ms asserted, then release and enable */
    W16(REG_PORTSC(p), (u16)(v | (1u << 9)));
    settle(60);
    v = R16(REG_PORTSC(p));
    W16(REG_PORTSC(p), (u16)(v & ~(1u << 9)));
    settle(10);
    v = R16(REG_PORTSC(p));
    if(!(v & (1u << 2))) W16(REG_PORTSC(p), (u16)(v | (1u << 2)));
    u32 guard = 1000000;
    while(guard-- && !(R16(REG_PORTSC(p)) & (1u << 2))) spin(1);
    v = R16(REG_PORTSC(p));
    /* clear the change bits (write-1-to-clear CSC/ENC) */
    W16(REG_PORTSC(p), (u16)(v | (1u << 1) | (1u << 3)));
    port_conn[p - 1] = true;
    bool ls = (v & (1u << 8)) != 0;            /* LSDA */
    serial_text("[UHCI] port "); serial_hex32(p);
    serial_text(ls ? ": low-speed device\r\n" : ": full-speed device\r\n");
    u8 na = addr_alloc();
    root_addr[p - 1] = na;
    if(na) uhci_enum_dev(na, ls, p, 0);
}

void uhci_stop(device_t *d){
    (void)d;
    if(present){ W16(REG_CMD, 0); present = false; }
}
driver_t uhci_driver = { "uhci", uhci_probe, uhci_start, uhci_stop };

bool uhci_present(void){ return present; }
