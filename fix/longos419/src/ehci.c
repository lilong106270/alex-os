#include "ehci.h"
#include "serial.h"
#include "usb_desc.h"    /* o139: parse config descriptors for HID endpoints */
#include "usb_input.h"   /* o139: input_keyboard/input_mouse shared queue */
#include "usb_msc.h"     /* s121: BOT CBW/CSW pure helpers */
#include "usb_hub.h"     /* s122: hub descriptor parse */

/* EHCI host controller driver (O29): PCI class 0C/03/20.
 *
 * Stage 1 (this file so far): controller takeover - BIOS semaphore
 * handoff, reset, CONFIGFLAG port routing, frame list + async head QH,
 * run, port power/reset. Stage 2 adds qTD control transfers for device
 * enumeration (see ehci_enum below).
 *
 * All waits are busy polls: start() runs from device_pci_scan inside
 * kernel_main, before the APIC timer and interrupts are up, so the tick
 * does not advance here (same discipline as hda.c). */

static inline void pci_outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u32 pci_inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static u32 pcfg(device_t *d, u8 o){ u32 a = 0x80000000u | ((u32)d->pci_bus << 16) | ((u32)d->pci_dev << 11) | ((u32)d->pci_func << 8) | (o & 0xfcu); pci_outl(0xcf8, a); return pci_inl(0xcfc); }
static void pcfgw(device_t *d, u8 o, u32 v){ u32 a = 0x80000000u | ((u32)d->pci_bus << 16) | ((u32)d->pci_dev << 11) | ((u32)d->pci_func << 8) | (o & 0xfcu); pci_outl(0xcf8, a); pci_outl(0xcfc, v); }

static void spin(u32 n){ for(u32 i = 0; i < n; i++) __asm__ volatile("pause"); }
/* rough millisecond-ish settle under TCG; reset timings only need
 * "at least" values, and guest loops run slower than wall clock here */
static void settle(u32 ms){ spin(ms * 200000u); }

static volatile u8 *mmio;          /* capability registers base */
static volatile u8 *op;            /* operational registers base */
static u32 nports;
static bool present;
static bool port_conn[16];
static u16 dev_vid[16], dev_pid[16];
static bool dev_ok[16];

static u32 R(u32 o){ return *(volatile u32 *)(op + o); }
static void W(u32 o, u32 v){ *(volatile u32 *)(op + o) = v; }
static u32 CR(u32 o){ return *(volatile u32 *)(mmio + o); }

/* operational register offsets */
#define USBCMD   0x00
#define USBSTS   0x04
#define USBINTR  0x08
#define PERIODICLISTBASE 0x14
#define ASYNCLISTADDR    0x18
#define CONFIGFLAG       0x40
#define PORTSC(n)        (0x44 + ((n) - 1) * 4)

static u32 frame_list[1024] __attribute__((aligned(4096)));
static u32 async_qh[8] __attribute__((aligned(32)));   /* one QH = 8 dwords */

bool ehci_probe(device_t *d){
    return d && d->bus == DEV_BUS_PCI && d->class_code == 0x0c
        && d->subclass == 0x03 && d->prog_if == 0x20;
}

static void ehci_enum(u32 port, u8 eps);
static void ehci_enum_addr(u32 port, u8 addr, u8 eps, u32 depth,
                           u8 hub_addr, u32 hub_port);

bool ehci_start(device_t *d){
    if(!ehci_probe(d) || !d->mmio_base) return false;
    /* PCI command: memory space + bus master on */
    u32 cmd = pcfg(d, 0x04);
    pcfgw(d, 0x04, (cmd & 0xffff0000u) | ((cmd & 0xffffu) | 0x6u));

    mmio = (volatile u8 *)(uptr)d->mmio_base;
    u32 caplen = CR(0) & 0xff;
    op = mmio + caplen;
    nports = CR(4) & 0xf;
    if(nports > 16) nports = 16;
    u32 hcc = CR(8);
    u32 eecp = (hcc >> 8) & 0xff;

    /* BIOS handoff: claim the OS semaphore, wait for BIOS to release */
    if(eecp >= 0x40){
        u32 legsup = pcfg(d, (u8)eecp);
        if(legsup & (1u << 16)){                       /* BIOS owned */
            pcfgw(d, (u8)eecp, legsup | (1u << 24));   /* OS owned = 1 */
            u32 guard = 5000000;
            while(guard-- && (pcfg(d, (u8)eecp) & (1u << 16))) spin(1);
        }
    }

    /* halt (if running) then reset */
    if(!(R(USBSTS) & (1u << 12))){
        W(USBCMD, R(USBCMD) & ~1u);
        u32 guard = 1000000;
        while(guard-- && !(R(USBSTS) & (1u << 12))) spin(1);
    }
    W(USBCMD, 1u << 1);                                /* HCRESET */
    { u32 guard = 1000000; while(guard-- && (R(USBCMD) & (1u << 1))) spin(1); }
    if(R(USBCMD) & (1u << 1)) { serial_text("[EHCI] reset stuck\r\n"); return false; }

    W(CONFIGFLAG, 1);                                  /* ports -> EHCI */
    W(USBINTR, 0);                                     /* polled, no IRQs */

    for(u32 i = 0; i < 1024; i++) frame_list[i] = 1;   /* all Terminate */
    W(PERIODICLISTBASE, (u32)(uptr)frame_list);
    W(0x10 /*CTRLDSSEGMENT*/, 0);

    /* async schedule head QH: self-linked, head-of-reclamation */
    for(int i = 0; i < 8; i++) async_qh[i] = 0;
    async_qh[0] = ((u32)(uptr)async_qh & ~0x1fu) | (1u << 1);   /* -> self, type QH */
    async_qh[1] = (1u << 15) | (2u << 12) | (64u << 16);        /* H, EPS=HS, maxpkt 64 */
    async_qh[2] = (1u << 30);                                   /* mult 1 */
    async_qh[3] = 1;                                            /* cur qTD: Terminate */
    async_qh[4] = 1;                                            /* next qTD: Terminate */
    async_qh[5] = 1;                                            /* alt next: Terminate */
    W(ASYNCLISTADDR, (u32)(uptr)async_qh);

    /* run + async schedule enable + periodic schedule enable (o139:
     * PSE bit 4; the frame list is all-Terminate until an interrupt
     * QH is linked in by ehci_intr_setup), 1024-entry frame list */
    W(USBCMD, (1u << 0) | (1u << 5) | (1u << 4));
    { u32 guard = 1000000; while(guard-- && (R(USBSTS) & (1u << 12))) spin(1); }
    if(R(USBSTS) & (1u << 12)) { serial_text("[EHCI] no run\r\n"); return false; }

    present = true;
    serial_text("[EHCI] controller ok ports="); serial_hex32(nports); serial_text("\r\n");

    /* power every port, then look for connections */
    for(u32 p = 1; p <= nports; p++) W(PORTSC(p), R(PORTSC(p)) | (1u << 12));
    settle(20);
    for(u32 p = 1; p <= nports; p++){
        u32 v = R(PORTSC(p));
        if(!(v & 1u)) continue;                          /* CCS: no device */
        if(v & (1u << 13)) continue;                     /* PO: companion owns it */
        /* port reset: >=50 ms asserted, then release; HS keeps PE */
        W(PORTSC(p), (v & ~(1u << 2)) | (1u << 8) | (1u << 12));
        settle(60);
        W(PORTSC(p), R(PORTSC(p)) & ~(1u << 8));
        u32 guard = 1000000;
        while(guard-- && (R(PORTSC(p)) & (1u << 8))) spin(1);
        settle(10);
        v = R(PORTSC(p));
        serial_text("[EHCI] port "); serial_hex32(p);
        if(ehci_portsc_enabled(v)){
            port_conn[p - 1] = true;
            serial_text(": high-speed device\r\n"); ehci_enum(p, 2);
        } else if(ehci_portsc_needs_companion(v)){
            /* s123 companion routing: PE clear after reset means a
             * FS/LS device, which EHCI cannot drive on a root port
             * (no TT there). Set PORT_OWNER to hand the port to the
             * companion UHCI/OHCI controller, which enumerates it
             * (uhci_start runs after us in PCI order, and
             * uhci_intr_poll hotplug covers the reverse order). */
            serial_text(": FS/LS companion handoff eps=");
            serial_hex32(ehci_portsc_eps(v)); serial_text("\r\n");
            W(PORTSC(p), ehci_portsc_handoff(v));
            settle(10);
        } else {
            serial_text(": device, not enabled (FS/LS?)\r\n");
        }
    }
    d->driver_data = (void *)1;
    return true;
}

/* ---- stage 2: control transfers on the async schedule ---- */

static u32 dev_qh[8] __attribute__((aligned(32)));
static u32 qtds[3][8] __attribute__((aligned(32)));
static u8 setup_buf[8] __attribute__((aligned(32)));
static u8 data_buf[256] __attribute__((aligned(4096)));

static void qtd_fill(u32 *q, u32 next, u32 pid, u32 toggle, void *buf, u32 len, bool ioc){
    for(int i = 0; i < 8; i++) q[i] = 0;
    q[0] = next;                                     /* next qTD */
    q[1] = 1;                                        /* alt next: Terminate */
    q[2] = (1u << 7)                                 /* Active */
         | (pid << 8)                                /* PID: 0 OUT 1 IN 2 SETUP */
         | (3u << 10)                                /* CERR = 3 */
         | (ioc ? (1u << 15) : 0)
         | (len << 16)
         | (toggle << 31);
    u32 b = (u32)(uptr)buf;
    q[3] = b;
    for(int i = 1; i < 5; i++) q[3 + i] = (b & ~0xfffu) + (u32)i * 0x1000u;
}

/* Run one control transfer on endpoint 0 of `addr` (max packet `mp`,
 * endpoint speed `eps`: 0 FS, 1 LS, 2 HS).
 * Returns bytes actually transferred in the DATA stage, or -1. */
static int ctrl_xfer(u8 addr, u16 mp, u8 eps, u8 hub_addr, u32 tt_port,
                     const u8 *setup, void *data, u16 want){
    int nq = 0;
    bool is_in = (setup[0] & 0x80) != 0;
    qtd_fill(qtds[0], 1, 2, 0, setup_buf, 8, false);
    nq = 1;
    if(want){
        u32 nx = (u32)(uptr)qtds[2];
        qtd_fill(qtds[1], nx, is_in ? 1 : 0, 1, data_buf, want, false);
        qtds[0][0] = (u32)(uptr)qtds[1];
        nq = 2;
    }
    qtd_fill(qtds[nq == 2 ? 2 : 1], 1, (want && is_in) ? 0 : 1, 1, data_buf, 0, true);
    if(nq == 1) qtds[0][0] = (u32)(uptr)qtds[1];
    int last = (nq == 2) ? 2 : 1;

    for(int i = 0; i < 8; i++) dev_qh[i] = 0;
    dev_qh[0] = ((u32)(uptr)async_qh & ~0x1fu) | (1u << 1);    /* -> head */
    dev_qh[1] = addr | ((u32)eps << 12) | ((u32)mp << 16)
              | (eps != 2 ? (1u << 27) : 0);   /* C: FS/LS control EP */
    dev_qh[2] = ehci_qh_epcap(tt_port, hub_addr, eps);  /* s122 split */
    dev_qh[3] = 0;
    dev_qh[4] = (u32)(uptr)qtds[0];                            /* overlay next */
    dev_qh[5] = 1;
    for(int i = 0; i < 8; i++) setup_buf[i] = setup[i];
    if(data && !is_in){ const u8 *s8 = (const u8 *)data; for(u32 i = 0; i < want; i++) data_buf[i] = s8[i]; }

    async_qh[0] = ((u32)(uptr)dev_qh & ~0x1fu) | (1u << 1);    /* splice in */
    u32 guard = 5000000;
    while(guard-- && (qtds[last][2] & (1u << 7))) spin(1);    /* Active */
    async_qh[0] = ((u32)(uptr)async_qh & ~0x1fu) | (1u << 1);  /* splice out */
    if(qtds[last][2] & ((1u << 7) | (1u << 6))) return -1;     /* stuck/halted */
    if(qtds[0][2] & (1u << 6)) return -1;
    int got = 0;
    if(want){
        if(qtds[1][2] & (1u << 6)) return -1;
        got = (int)want - (int)((qtds[1][2] >> 16) & 0x7fff);
        if(is_in && data){ u8 *d8 = (u8 *)data; for(int i = 0; i < got; i++) d8[i] = data_buf[i]; }
    }
    return got;
}

/* ---- o139: interrupt transfers on the periodic schedule ---- */

/* One interrupt slot per port (16 ports max). The QH is 12 dwords:
 * the overlay (dwords 4-11: next qTD, alt next, token, bufptr[5])
 * lives in the QH itself, so the array must hold all of it. */
static u32 int_qh[16][16] __attribute__((aligned(32)));
static u32 int_qtd[16][8] __attribute__((aligned(32)));
static u8  int_buf[16][64] __attribute__((aligned(32)));
static bool int_active[16], int_is_kbd[16];
static u32 int_port[16];   /* s122: root port per slot (downstream HID) */
static u16 int_mplen[16];
static u32 int_head;              /* phys ptr of first interrupt QH, 0 = none */
static u32 int_tail;              /* phys ptr of last interrupt QH, 0 = none */
static u32 int_magic;             /* 0xE139 once int_state_init() has run */
static volatile u32 ehci_in_total; /* o139 diag: harvested reports */

/* o139 root-cause fix: this boot chain does NOT guarantee zeroed
 * bss for these statics (int_head was observed holding 0x14CB5000
 * at first use, which sent the old chain walk into a self-loop at
 * address 0). Never trust initial values: check a magic cookie
 * and initialise explicitly on first use. */
static void int_state_init(void){
    int_head = 0;
    int_tail = 0;
    ehci_in_total = 0;
    for(int i = 0; i < 16; i++){
        int_active[i] = false;
        int_is_kbd[i] = false;
        int_mplen[i] = 0;
        int_port[i] = 0;
    }
    int_magic = 0xE139u;
}

static void int_rearm(u32 slot){
    u32 *qh = int_qh[slot];
    u32 *qtd = int_qtd[slot];
    u16 mp = int_mplen[slot];
    /* Re-fill the qTD, then re-point the QH overlay at it. Both are
     * written so the re-arm works whether the HC executes from the
     * overlay directly or re-fetches the qTD into it. DTC=0, so the
     * data toggle is carried by the QH overlay, not the qTD. */
    qtd_fill(qtd, 1, 1, 0, int_buf[slot], mp, true);
    qh[4] = (u32)(uptr)qtd;
    qh[5] = 1;
    qh[6] = qtd[2];
    for(int i = 0; i < 5; i++) qh[7 + i] = qtd[3 + i];
}

static void int_link(u32 slot){
    u32 *qh = int_qh[slot];
    if(!int_head){
        /* First interrupt QH: every frame-list entry points at it
         * (1 ms poll; the QH's S-mask, not the frame placement,
         * is what a real HC uses for longer intervals). */
        for(u32 i = 0; i < 1024; i++)
            frame_list[i] = ((u32)(uptr)qh & ~0x1fu) | (1u << 1);
        int_head = (u32)(uptr)qh;
    } else {
        /* Append via the remembered tail — never walk the chain:
         * following link pointers is an unbounded-loop hazard if a
         * link value is ever corrupted (o139 root cause). */
        ((u32 *)(uptr)int_tail)[0] =
            ((u32)(uptr)qh & ~0x1fu) | (1u << 1);
    }
    int_tail = (u32)(uptr)qh;
    qh[0] = 1;                                 /* tail: Terminate */
}

/* Arm one interrupt IN endpoint: fill the QH + qTD and link it into
 * the periodic schedule. Called from ehci_enum after SET_CONFIGURATION. */
static void ehci_intr_setup(u32 port, u8 addr, u8 eps, u8 hub_addr,
                            u32 hub_port, u8 ep, u16 mp, u8 interval,
                            bool is_kbd){
    (void)interval;                            /* frame list polls every 1 ms */
    if(int_magic != 0xE139u) int_state_init();
    if(port < 1 || port > 16) return;
    u32 slot = port - 1;
    if(int_active[slot]){          /* s122: downstream HID, find free */
        slot = 16;
        for(u32 i = 0; i < 16; i++) if(!int_active[i]){ slot = i; break; }
        if(slot >= 16) return;
    }
    if(mp == 0 || mp > 64) mp = 64;
    u32 *qh = int_qh[slot];
    u32 *qtd = int_qtd[slot];
    u8 *buf = int_buf[slot];
    qtd_fill(qtd, 1, 1, 0, buf, mp, true);     /* IN, toggle 0, IOC */
    for(int i = 0; i < 12; i++) qh[i] = 0;
    qh[0] = 1;                                 /* tail until linked */
    /* epchar: RL=0 (NAK counter off: idle HID NAKs forever without
     * deactivating the QH), H=0, DTC=0, EPS, EP, DEVADDR, MPLEN */
    qh[1] = addr | ((u32)(ep & 0xfu) << 8) | ((u32)eps << 12) | ((u32)mp << 16);
    /* epcap: MULT=1; PORTNUM/HUBADDR only matter for FS/LS splits.
     * HS: S-mask 0x01 (microframe 0), C-mask 0. FS/LS: start-split in
     * microframe 0, complete-splits in microframes 2-4 (spec 4.7.2). */
    qh[2] = ehci_qh_epcap(hub_port ? hub_port : port, hub_addr, eps);
    qh[3] = 0;                                 /* current qTD */
    qh[4] = (u32)(uptr)qtd;                    /* overlay next */
    qh[5] = 1;                                 /* overlay alt: Terminate */
    qh[6] = qtd[2];                            /* overlay token */
    for(int i = 0; i < 5; i++) qh[7 + i] = qtd[3 + i];
    int_active[slot] = true;
    int_is_kbd[slot] = is_kbd;
    int_mplen[slot] = mp;
    int_port[slot] = port;
    int_link(slot);
    serial_text("[EHCI] intr armed port="); serial_hex32(port);
    serial_text(" ep="); serial_hex32(ep);
    serial_text(" eps="); serial_hex32(eps);
    serial_text(is_kbd ? " kbd\r\n" : " mouse\r\n");
}

/* o139: poll completed interrupt qTDs and feed reports into the shared
 * input queue (same entry as the xHCI HID path). Called from drain()
 * and from the SEAT_POLL consumer (o138 rule: the shell pump parks
 * inside lxrun, so seat consumers must pump themselves). */
void ehci_intr_poll(void){
    if(int_magic != 0xE139u) int_state_init();
    if(!present) return;
    for(u32 slot = 0; slot < 16; slot++){
        if(!int_active[slot]) continue;
        u32 *qtd = int_qtd[slot];
        u32 tok = qtd[2];
        if(tok & (1u << 7)) continue;         /* still Active */
        u16 mp = int_mplen[slot];
        u32 resid = (tok >> 16) & 0x7fff;
        u32 got = (resid <= mp) ? (mp - resid) : 0;
        if(tok & (1u << 6)){
            serial_text("[EHCI] intr halted port="); serial_hex32(slot + 1);
            serial_text("\r\n");
            int_rearm(slot);
            continue;
        }
        if(got){
            if(ehci_in_total < 8)
                serial_text(int_is_kbd[slot] ? "[EHCI] rpt kbd\r\n"
                                             : "[EHCI] rpt mouse\r\n");
            ehci_in_total++;
            if(int_is_kbd[slot]) input_keyboard(int_buf[slot], got);
            else input_mouse(int_buf[slot], got);
        }
        int_rearm(slot);
    }
}

static u8 enum_buf[256] __attribute__((aligned(4096)));

/* ---- s121: bulk transfers + MSC BOT probe on the async schedule ---- */
static u32 bulk_qh[16] __attribute__((aligned(32)));
static u32 bulk_qtd[8] __attribute__((aligned(32)));
static u8 bulk_buf[512] __attribute__((aligned(4096)));
static u8 bulk_cbw[31] __attribute__((aligned(32)));
static u8 bulk_csw[13] __attribute__((aligned(32)));
static u32 bulk_tgl_in, bulk_tgl_out;   /* data toggles, reset per claim */

/* One bulk transfer (len <= 512). DTC=1: toggle comes from the qTD
 * and is kept across transfers, flipping once per packet sent. */
static bool bulk_xfer(u32 port, u8 addr, u8 eps, u8 hub_addr,
                      u32 hub_port, u8 ep, u16 mps,
                      bool in, void *buf, u32 len, u32 *actual){
    if(len > 512 || !mps) return false;
    u32 *tgl = in ? &bulk_tgl_in : &bulk_tgl_out;
    if(!in){ const u8 *s8 = (const u8 *)buf;
             for(u32 i = 0; i < len; i++) bulk_buf[i] = s8[i]; }
    qtd_fill(bulk_qtd, 1, in ? 1 : 0, *tgl, bulk_buf, len, true);
    bulk_qtd[2] = ehci_qtd_token(in ? 1 : 0, *tgl, len, true);
    for(int i = 0; i < 16; i++) bulk_qh[i] = 0;
    bulk_qh[0] = ((u32)(uptr)async_qh & ~0x1fu) | (1u << 1);
    bulk_qh[1] = ehci_qh_epchar(addr, ep, eps, mps, true, false);
    bulk_qh[2] = ehci_qh_epcap(hub_port ? hub_port : port, hub_addr, eps);
    bulk_qh[4] = (u32)(uptr)bulk_qtd;
    bulk_qh[5] = 1;
    async_qh[0] = ((u32)(uptr)bulk_qh & ~0x1fu) | (1u << 1);
    u32 guard = 5000000;
    while(guard-- && ehci_qtd_active(bulk_qtd[2])) spin(1);
    async_qh[0] = ((u32)(uptr)async_qh & ~0x1fu) | (1u << 1);
    if(ehci_qtd_active(bulk_qtd[2]) || ehci_qtd_halted(bulk_qtd[2]))
        return false;
    u32 resid = ehci_qtd_residual(bulk_qtd[2]);
    u32 got = resid <= len ? len - resid : 0;
    if(actual) *actual = got;
    if(got){
        u32 pkts = (got + mps - 1) / mps;
        if(pkts & 1u) *tgl ^= 1u;
    }
    if(in && buf){ u8 *d8 = (u8 *)buf;
                   for(u32 i = 0; i < got; i++) d8[i] = bulk_buf[i]; }
    return true;
}

static u32 bot_tag;
static bool ehci_bot(u32 port, u8 addr, u8 eps, u8 hub_addr, u32 hub_port,
                     usb_endpoint_info_t *ein, usb_endpoint_info_t *eout,
                     const u8 *cdb, u8 cdb_len, void *data, u32 len,
                     bool in){
    u32 tag = ++bot_tag, act = 0;
    usb_bot_cbw(bulk_cbw, tag, len, in, cdb, cdb_len);
    if(!bulk_xfer(port, addr, eps, hub_addr, hub_port,
                  eout->address & 0xfu, eout->max_packet,
                  false, bulk_cbw, 31, &act) || act != 31) return false;
    if(len && !bulk_xfer(port, addr, eps, hub_addr, hub_port,
                         (in ? ein : eout)->address & 0xfu,
                         (in ? ein : eout)->max_packet, in, data, len, &act))
        return false;
    if(!bulk_xfer(port, addr, eps, hub_addr, hub_port,
                  ein->address & 0xfu, ein->max_packet,
                  true, bulk_csw, 13, &act) || act != 13) return false;
    return usb_bot_csw_status(bulk_csw, tag, 0) == 0;
}

/* Claim probe for a BOT/SCSI device: INQUIRY, TUR, READ CAPACITY,
 * READ(10) LBA0. Prints PASS with sector count on success. */
static void ehci_msc_probe(u32 port, u8 addr, u8 eps, u8 hub_addr,
                           u32 hub_port,
                           usb_endpoint_info_t *ein,
                           usb_endpoint_info_t *eout){
    static u8 inq[36] __attribute__((aligned(32)));
    static u8 cap[8] __attribute__((aligned(32)));
    static u8 sec[512] __attribute__((aligned(32)));
    bulk_tgl_in = 0; bulk_tgl_out = 0; bot_tag = 0;
    const u8 c_inq[6] = {0x12,0,0,0,36,0};
    const u8 c_tur[6] = {0x00,0,0,0,0,0};
    const u8 c_cap[10] = {0x25,0,0,0,0,0,0,0,0,0};
    const u8 c_rd[10] = {0x28,0,0,0,0,0,0,0,1,0};
    bool ok = ehci_bot(port, addr, eps, hub_addr, hub_port, ein, eout, c_inq, 6, inq, 36, true)
           && ehci_bot(port, addr, eps, hub_addr, hub_port, ein, eout, c_tur, 6, 0, 0, false)
           && ehci_bot(port, addr, eps, hub_addr, hub_port, ein, eout, c_cap, 10, cap, 8, true);
    u32 last = ok ? (((u32)cap[0]<<24)|((u32)cap[1]<<16)
                     |((u32)cap[2]<<8)|cap[3]) : 0;
    u32 blksz = ok ? (((u32)cap[4]<<24)|((u32)cap[5]<<16)
                      |((u32)cap[6]<<8)|cap[7]) : 0;
    if(ok && blksz == 512)
        ok = ehci_bot(port, addr, eps, hub_addr, hub_port, ein, eout, c_rd, 10, sec, 512, true);
    serial_text("[EHCI] MSC ");
    if(ok){ serial_text("PASS sectors="); serial_hex32(last + 1); }
    else serial_text("FAIL");
    serial_text(" blksz="); serial_hex32(blksz); serial_text("\r\n");
}

/* s122: hub downstream enumeration (one tier). Hub class requests
 * over the async schedule; each connected downstream port is powered,
 * reset, and enumerated with its own address and EPS from the port
 * status HS/LS bits. FS/LS downstream of a HS hub carries the TT
 * (hub addr/port) in every QH epcap via ctrl/bulk/intr setup. */
static u32 ehci_addr_magic;   /* 0xE122 once allocator initialised */
static u8 ehci_next_addr;
static void ehci_hub_downstream(u32 port, u8 hub_addr, u8 hub_eps,
                                u16 hub_mp){
    u8 setup[8]; u8 hd[9];
    ehci_setup(setup, 0xA0, 0x06, 0x2900, 0, 9);
    if(ctrl_xfer(hub_addr, hub_mp, hub_eps, 0, port, setup, hd, 9) < 9){
        serial_text("[EHCI] hub: no hub desc\r\n"); return;
    }
    u8 nports = 0, ttt = 0; u16 pwr_ms = 0;
    if(!usb_hub_parse_desc(hd, 9, &nports, &ttt, &pwr_ms)){
        serial_text("[EHCI] hub: bad hub desc\r\n"); return;
    }
    serial_text("[EHCI] hub ports="); serial_hex32(nports);
    serial_text("\r\n");
    for(u32 p = 1; p <= nports && p <= 15; p++){
        ehci_setup(setup, 0x23, 0x03, EHCI_HUB_FEAT_PORT_POWER, (u16)p, 0);
        ctrl_xfer(hub_addr, hub_mp, hub_eps, 0, port, setup, 0, 0);
    }
    settle(pwr_ms ? pwr_ms : 20);
    u32 found = 0;
    for(u32 p = 1; p <= nports && p <= 15; p++){
        u8 st[4] = {0,0,0,0};
        ehci_setup(setup, 0xA3, 0x00, 0, (u16)p, 4);
        if(ctrl_xfer(hub_addr, hub_mp, hub_eps, 0, port, setup, st, 4) < 4)
            continue;
        u16 status = (u16)st[0] | ((u16)st[1] << 8);
        if(!ehci_hub_port_connected(status)) continue;
        ehci_setup(setup, 0x23, 0x03, EHCI_HUB_FEAT_PORT_RESET, (u16)p, 0);
        ctrl_xfer(hub_addr, hub_mp, hub_eps, 0, port, setup, 0, 0);
        settle(60);
        ehci_setup(setup, 0xA3, 0x00, 0, (u16)p, 4);
        if(ctrl_xfer(hub_addr, hub_mp, hub_eps, 0, port, setup, st, 4) < 4)
            continue;
        status = (u16)st[0] | ((u16)st[1] << 8);
        ehci_setup(setup, 0x23, 0x01, EHCI_HUB_FEAT_C_PORT_RESET, (u16)p, 0);
        ctrl_xfer(hub_addr, hub_mp, hub_eps, 0, port, setup, 0, 0);
        ehci_setup(setup, 0x23, 0x01, EHCI_HUB_FEAT_C_PORT_CONNECTION,
                   (u16)p, 0);
        ctrl_xfer(hub_addr, hub_mp, hub_eps, 0, port, setup, 0, 0);
        serial_text("[EHCI] hub port "); serial_hex32(p);
        serial_text(" status="); serial_hex32(status); serial_text("\r\n");
        if(!ehci_hub_port_enabled(status)) continue;
        if(ehci_addr_magic != 0xE122u){
            ehci_next_addr = 16; ehci_addr_magic = 0xE122u;
        }
        if(ehci_next_addr > 120) continue;
        u8 daddr = ehci_next_addr++;
        found++;
        ehci_enum_addr(port, daddr, ehci_hub_port_eps(status), 1,
                       hub_addr, p);
    }
    serial_text("[EHCI] hub downstream ");
    serial_text(found ? "PASS count=" : "FAIL count=");
    serial_hex32(found); serial_text("\r\n");
}

static void ehci_enum(u32 port, u8 eps){
    ehci_enum_addr(port, (u8)(port + 1), eps, 0, 0, 0);
}

/* Full enumeration of one device; fills dev_vid/pid/ok at depth 0.
 * depth 1 = hub downstream (hub_addr/hub_port name the TT). */
static void ehci_enum_addr(u32 port, u8 addr, u8 eps, u32 depth,
                           u8 hub_addr, u32 hub_port){
    static const u8 get_dev8[8]  = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x08, 0x00 };
    static const u8 get_dev18[8] = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x12, 0x00 };
    static const u8 get_cfg9[8]  = { 0x80, 0x06, 0x00, 0x02, 0x00, 0x00, 0x09, 0x00 };
    u32 tt_port = hub_port ? hub_port : port;
    if(ctrl_xfer(0, 64, eps, hub_addr, tt_port, get_dev8, enum_buf, 8) < 8) { serial_text("[EHCI] enum: no dev desc\r\n"); return; }
    u16 mp = enum_buf[7] ? enum_buf[7] : 64;
    u8 set_addr[8] = { 0x00, 0x05, addr, 0x00, 0x00, 0x00, 0x00, 0x00 };
    if(ctrl_xfer(0, mp, eps, hub_addr, tt_port, set_addr, 0, 0) < 0) { serial_text("[EHCI] enum: set_addr failed\r\n"); return; }
    settle(5);                                       /* address recovery */
    if(ctrl_xfer(addr, mp, eps, hub_addr, tt_port, get_dev18, enum_buf, 18) < 18) { serial_text("[EHCI] enum: desc18 failed\r\n"); return; }
    u16 vid = (u16)(enum_buf[8] | (enum_buf[9] << 8));
    u16 pid = (u16)(enum_buf[10] | (enum_buf[11] << 8));
    u8 cls = enum_buf[4];
    usb_interface_info_t iface; usb_hid_info_t hid;
    usb_endpoint_info_t ep; u32 ec = 0;
    bool hid_found = false;
    u16 cfg_total = 0;
    if(ctrl_xfer(addr, mp, eps, hub_addr, tt_port, get_cfg9, enum_buf, 9) >= 9){
        u16 total = (u16)(enum_buf[2] | (enum_buf[3] << 8));
        u8 cfgval = enum_buf[5];
        if(total > 9 && total <= 256){
            u8 get_cfg_full[8] = { 0x80, 0x06, 0x00, 0x02, 0x00, 0x00,
                                   (u8)total, (u8)(total >> 8) };
            if(ctrl_xfer(addr, mp, eps, hub_addr, tt_port, get_cfg_full, enum_buf, total) >= (int)total){
                hid_found = usb_parse_config(enum_buf, total, &iface, &hid, &ep, &ec);
                cfg_total = total;
            }
        }
        u8 set_cfg[8] = { 0x00, 0x09, cfgval, 0x00, 0x00, 0x00, 0x00, 0x00 };
        ctrl_xfer(addr, mp, eps, hub_addr, tt_port, set_cfg, 0, 0);
    }
    if(hid_found && iface.class_code == 3
       && (iface.protocol == 1 || iface.protocol == 2)
       && (ep.attributes & 3) == 3){
        ehci_intr_setup(port, addr, eps, hub_addr, hub_port, ep.address,
                        ep.max_packet, ep.interval, iface.protocol == 1);
    } else if(hid_found && iface.class_code == 3){
        serial_text("[EHCI] HID proto="); serial_hex32(iface.protocol);
        serial_text(" (not kbd/mouse, no intr QH)\r\n");
    }
    /* s121: BOT/SCSI mass storage claim over EHCI bulk */
    if(hid_found && iface.class_code == 8 && cfg_total){
        usb_endpoint_info_t ein, eout;
        if(usb_parse_bulk_eps(enum_buf, cfg_total, &ein, &eout))
            ehci_msc_probe(port, addr, eps, hub_addr, hub_port, &ein, &eout);
        else serial_text("[EHCI] MSC FAIL no bulk eps\r\n");
    }
    if(depth == 0){
        dev_vid[port - 1] = vid; dev_pid[port - 1] = pid;
        dev_ok[port - 1] = true;
    }
    if(depth) serial_text("[EHCI] hub downstream enumerated vid=");
    else { serial_text("[EHCI] port "); serial_hex32(port);
           serial_text(": enumerated vid="); }
    serial_hex32(vid);
    serial_text(" pid="); serial_hex32(pid);
    serial_text(" class="); serial_hex32(cls); serial_text("\r\n");
    /* s122: hub class -> downstream enumeration (one tier) */
    if(depth == 0 && (cls == 9 || (hid_found && iface.class_code == 9)))
        ehci_hub_downstream(port, addr, eps, mp);
}

void ehci_stop(device_t *d){ (void)d; if(present){ W(USBCMD, R(USBCMD) & ~1u); present = false; } }
driver_t ehci_driver = { "ehci", ehci_probe, ehci_start, ehci_stop };

bool ehci_present(void){ return present; }
u32 ehci_port_count(void){ return nports; }
bool ehci_port_connected(u32 port){ return port >= 1 && port <= 16 && port_conn[port - 1]; }
bool ehci_device_info(u32 port, u16 *vid, u16 *pid){
    if(port < 1 || port > 16 || !dev_ok[port - 1]) return false;
    *vid = dev_vid[port - 1]; *pid = dev_pid[port - 1]; return true;
}

static void apnd(char *buf, u32 cap, u32 *n, const char *s){ while(*s && *n + 1 < cap) buf[(*n)++] = *s++; }
static void apnd_dec(char *buf, u32 cap, u32 *n, u32 v){ char t[12]; int k = 0; if(!v) t[k++] = '0'; while(v){ t[k++] = (char)('0' + v % 10); v /= 10; } while(k) buf[(*n)++] = t[--k]; }
static void apnd_hex4(char *buf, u32 cap, u32 *n, u16 v){ const char *H = "0123456789ABCDEF"; for(int i = 12; i >= 0; i -= 4) if(*n + 1 < cap) buf[(*n)++] = H[(v >> i) & 0xf]; }

/* O29: one-line summary for the System Monitor, e.g.
 * "EHCI: 6 ports, dev 46F4:0001 (High-Speed)". False when absent. */
bool ehci_summary(char *buf, u32 cap){
    if(!present || cap < 24) return false;
    u32 n = 0;
    apnd(buf, cap, &n, "EHCI: "); apnd_dec(buf, cap, &n, nports); apnd(buf, cap, &n, " ports");
    for(u32 p = 1; p <= nports && p <= 16; p++){
        u16 vid, pid;
        if(ehci_device_info(p, &vid, &pid)){
            apnd(buf, cap, &n, ", dev "); apnd_hex4(buf, cap, &n, vid);
            apnd(buf, cap, &n, ":"); apnd_hex4(buf, cap, &n, pid);
            apnd(buf, cap, &n, " (High-Speed)");
            break;
        }
        if(ehci_port_connected(p)){ apnd(buf, cap, &n, ", dev present"); break; }
    }
    buf[n] = 0;
    return true;
}
