#include "r8169.h"
#ifndef R8169_HOST_TEST
#include "pci.h"
#include "net.h"
#include "serial.h"
#include "memory.h"
#endif

/* Register map (RTL8168/8111 public documentation) */
#define R_MAC0      0x00
#define R_TXDESC_LO 0x20
#define R_TXDESC_HI 0x24
#define R_CHIPCMD   0x37
#define R_TXPOLL    0x38
#define R_INTRMASK  0x3C
#define R_INTRSTAT  0x3E
#define R_TXCFG     0x40
#define R_RXCFG     0x44
#define R_CFG9346   0x50
#define R_CONFIG1   0x51
#define R_PHYSTAT   0x6C
#define R_CPLUSCMD  0xE0
#define R_RXDESC_LO 0xE4
#define R_RXDESC_HI 0xE8
#define R_MAXTX     0xEC
#define R_RXMAXSIZE 0xDA

#define DESC_OWN (1u << 31)
#define DESC_EOR (1u << 30)
#define DESC_FS  (1u << 29)
#define DESC_LS  (1u << 28)

u32 r8169_tx_opts1(u32 len, bool eor) {
    return DESC_OWN | DESC_FS | DESC_LS | (eor ? DESC_EOR : 0) | (len & 0xFFFFu);
}
u32 r8169_rx_opts1(u32 bufsize, bool eor) {
    return DESC_OWN | (eor ? DESC_EOR : 0) | (bufsize & 0x3FFFu);
}
bool r8169_desc_owned(u32 opts1) { return (opts1 & DESC_OWN) != 0; }
u32 r8169_rx_len(u32 opts1) { return opts1 & 0x3FFFu; }

#ifndef R8169_HOST_TEST
#define RING_N 32
#define BUF_SZ 2048
typedef struct { volatile u32 opts1, opts2, addr_lo, addr_hi; } desc_t;
typedef struct {
    volatile u8 *mmio;
    desc_t *tx_ring, *rx_ring;
    u8 *tx_buf[RING_N], *rx_buf[RING_N];
    u32 tx_next, rx_next;
    u8 mac[6];
    bool ready;
} r8169_t;
static r8169_t cards[R8169_MAX];
static u32 card_n;
static u32 r8169_magic;

static u8 r8(r8169_t *c, u32 o) { return *(volatile u8 *)(c->mmio + o); }
static u16 r16(r8169_t *c, u32 o) { return *(volatile u16 *)(c->mmio + o); }
static u32 r32(r8169_t *c, u32 o) { return *(volatile u32 *)(c->mmio + o); }
static void w8(r8169_t *c, u32 o, u8 v) { *(volatile u8 *)(c->mmio + o) = v; }
static void w16(r8169_t *c, u32 o, u16 v) { *(volatile u16 *)(c->mmio + o) = v; }
static void w32(r8169_t *c, u32 o, u32 v) { *(volatile u32 *)(c->mmio + o) = v; }

static bool card_tx(r8169_t *c, const u8 *frame, u32 len) {
    if (!c->ready || len < 14 || len > 1518) return false;
    u32 i = c->tx_next;
    desc_t *d = &c->tx_ring[i];
    for (u32 t = 0; t < 200000 && r8169_desc_owned(d->opts1); t++)
        __asm__ volatile("pause");
    if (r8169_desc_owned(d->opts1)) return false;
    for (u32 k = 0; k < len; k++) c->tx_buf[i][k] = frame[k];
    d->opts2 = 0;
    d->addr_lo = (u32)(uptr)c->tx_buf[i];
    d->addr_hi = (u32)((u64)(uptr)c->tx_buf[i] >> 32);
    __asm__ volatile("mfence" ::: "memory");
    d->opts1 = r8169_tx_opts1(len, i == RING_N - 1);
    w8(c, R_TXPOLL, 0x40);               /* poll normal priority queue */
    c->tx_next = (i + 1) % RING_N;
    return true;
}
static void card_rx_poll(r8169_t *c) {
    if (!c->ready) return;
    for (u32 n = 0; n < RING_N; n++) {
        u32 i = c->rx_next;
        desc_t *d = &c->rx_ring[i];
        if (r8169_desc_owned(d->opts1)) break;
        u32 len = r8169_rx_len(d->opts1);
        if (len >= 14 && len <= BUF_SZ)
            netdev_rx_deliver(c->rx_buf[i], len > 4 ? len - 4 : len); /* strip FCS */
        d->opts2 = 0;
        d->addr_lo = (u32)(uptr)c->rx_buf[i];
        d->addr_hi = (u32)((u64)(uptr)c->rx_buf[i] >> 32);
        __asm__ volatile("mfence" ::: "memory");
        d->opts1 = r8169_rx_opts1(BUF_SZ, i == RING_N - 1);
        c->rx_next = (i + 1) % RING_N;
    }
    w16(c, R_INTRSTAT, 0xFFFF);          /* ack all, polling mode */
}
/* trampolines: netdev registry fn pointers carry no context */
#define TRAMP(n) \
    static bool tx_##n(const u8 *f, u32 l) { return card_tx(&cards[n], f, l); } \
    static void rx_##n(void) { card_rx_poll(&cards[n]); }
TRAMP(0) TRAMP(1) TRAMP(2) TRAMP(3)
static bool (*const tx_fns[R8169_MAX])(const u8 *, u32) = {tx_0, tx_1, tx_2, tx_3};
static void (*const rx_fns[R8169_MAX])(void) = {rx_0, rx_1, rx_2, rx_3};

static bool card_init(r8169_t *c, const pci_device_t *dv) {
    u64 bar = dv->bars[2] ? dv->bars[2] : dv->bars[0];  /* BAR2 MMIO on 8168 */
    if (!bar || dv->bar_is_io[dv->bars[2] ? 2 : 0]) return false;
    u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
    pci_write16(dv->bus, dv->dev, dv->func, 0x04, (u16)(cmd | 0x0002 | 0x0004));
    c->mmio = (volatile u8 *)(uptr)(bar & ~0xFULL);
    /* reset */
    w8(c, R_CHIPCMD, 0x10);
    for (u32 t = 0; t < 100000 && (r8(c, R_CHIPCMD) & 0x10); t++)
        __asm__ volatile("pause");
    if (r8(c, R_CHIPCMD) & 0x10) return false;
    for (int k = 0; k < 6; k++) c->mac[k] = r8(c, R_MAC0 + k);
    /* rings + buffers from PMM (identity-mapped physical) */
    u64 txr = pmm_alloc_frames(1), rxr = pmm_alloc_frames(1);
    if (!txr || !rxr) return false;
    c->tx_ring = (desc_t *)(uptr)txr;
    c->rx_ring = (desc_t *)(uptr)rxr;
    for (u32 i = 0; i < RING_N; i++) {
        u64 tb = pmm_alloc_frames(1), rb = pmm_alloc_frames(1);
        if (!tb || !rb) return false;
        c->tx_buf[i] = (u8 *)(uptr)tb;
        c->rx_buf[i] = (u8 *)(uptr)rb;
        c->tx_ring[i].opts1 = (i == RING_N - 1) ? DESC_EOR : 0;
        c->tx_ring[i].opts2 = 0;
        c->rx_ring[i].opts2 = 0;
        c->rx_ring[i].addr_lo = (u32)rb;
        c->rx_ring[i].addr_hi = (u32)(rb >> 32);
        c->rx_ring[i].opts1 = r8169_rx_opts1(BUF_SZ, i == RING_N - 1);
    }
    w8(c, R_CFG9346, 0xC0);              /* unlock config registers */
    w16(c, R_RXMAXSIZE, 1536);
    w8(c, R_MAXTX, 0x3B);                /* 0x3B * 128 = 7552 max TX */
    w32(c, R_TXCFG, 0x03000700u);        /* IFG + DMA burst unlimited */
    w32(c, R_RXCFG, 0x0000E70Eu);        /* fifo/burst + accept match/bcast/mcast */
    w16(c, R_CPLUSCMD, (u16)(r16(c, R_CPLUSCMD) | 0x0001)); /* Rx checksum offload off path safe */
    w32(c, R_TXDESC_LO, (u32)txr);
    w32(c, R_TXDESC_HI, (u32)(txr >> 32));
    w32(c, R_RXDESC_LO, (u32)rxr);
    w32(c, R_RXDESC_HI, (u32)(rxr >> 32));
    w16(c, R_INTRMASK, 0);               /* polling */
    w8(c, R_CHIPCMD, 0x0C);              /* RxEn | TxEn */
    w8(c, R_CFG9346, 0x00);              /* lock */
    c->tx_next = 0; c->rx_next = 0; c->ready = true;
    serial_text("[R8169] init mac=");
    for (int k = 0; k < 6; k++) {
        const char *hx = "0123456789abcdef";
        char s[3] = {hx[c->mac[k] >> 4], hx[c->mac[k] & 15], 0};
        serial_text(s); if (k < 5) serial_text(":");
    }
    serial_text(" phy="); serial_hex32(r8(c, R_PHYSTAT));
    serial_text(" (unverified on real hw)\r\n");
    return true;
}

u32 r8169_init_all(void) {
    if (r8169_magic == 0x8169A11u) return card_n;
    r8169_magic = 0x8169A11u;
    card_n = 0;
    for (u32 i = 0; i < pci_count() && card_n < R8169_MAX; i++) {
        const pci_device_t *dv = pci_device(i);
        if (!dv || dv->vendor != 0x10EC) continue;
        if (dv->device != 0x8168 && dv->device != 0x8161 &&
            dv->device != 0x8169 && dv->device != 0x8111) continue;
        r8169_t *c = &cards[card_n];
        for (u32 k = 0; k < sizeof(*c); k++) ((u8 *)c)[k] = 0;
        if (!card_init(c, dv)) {
            serial_text("[R8169] init FAIL dev=");
            serial_hex32(dv->device); serial_text("\r\n");
            continue;
        }
        if (netdev_register_external("RTL8168", c->mac,
                                     tx_fns[card_n], rx_fns[card_n]))
            card_n++;
    }
    if (card_n) {
        serial_text("[R8169] cards="); serial_hex32(card_n); serial_text("\r\n");
    }
    return card_n;
}
#endif
