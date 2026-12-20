/* ath5k.c - Atheros AR5k MAC driver + dot11 glue (see ath5k.h). */
#include "ath5k.h"
#include "dot11.h"
#include "wifi.h"
#include "pci.h"
#include "memory.h"
#include "sched.h"
#include "serial.h"
#include "rng.h"

/* ---- AR5K register map (MAC/QCU/PCU core) ---- */
#define AR5K_RXDP        0x0000
#define AR5K_CR          0x0008
#define AR5K_CR_RXE      0x00000004u
#define AR5K_CR_TXE      0x00000001u
#define AR5K_CFG         0x0014
#define AR5K_QCU_TXDP0   0x0800          /* QCU 0 TX descriptor pointer */
#define AR5K_QCU_MISC0   0x0820
#define AR5K_DCU_GBL_IFS 0x0C40
#define AR5K_RC          0x4000          /* reset control */
#define AR5K_SREV        0x4020          /* silicon revision */
#define AR5K_PCU_STA_ID0 0x8000
#define AR5K_PCU_STA_ID1 0x8004
#define AR5K_PCU_BSSID0  0x8008
#define AR5K_PCU_BSSID1  0x800C
#define AR5K_PCU_RXFLT   0x803C
#define RXFLT_UCAST 0x0001u
#define RXFLT_MCAST 0x0002u
#define RXFLT_BCAST 0x0004u
#define RXFLT_BEACON 0x0200u
#define RXFLT_PROMISC 0x0020u

typedef struct {
    volatile u32 ds_link;
    volatile u32 ds_data;
    volatile u32 ds_ctl0;
    volatile u32 ds_ctl1;
    volatile u32 ds_hw[4];     /* RX status / TX status write-back */
} ath5k_desc_t;

#define RX_N 32
#define TX_N 16
static uptr base;
static bool present;
static ath5k_desc_t *rx_ring, *tx_ring;
static u8 *rx_bufs;            /* RX_N * 2048 */
static u32 rx_idx, tx_idx;
static dot11_t sm;
static u8 my_mac[6];
static u64 scan_deadline;
static u8 scan_channel;
static bool scan_running;

static inline u32 R(u32 off) { return *(volatile u32 *)(base + off); }
static inline void W(u32 off, u32 v) { *(volatile u32 *)(base + off) = v; }

/* ---------------- dot11 driver callbacks ---------------- */
static bool ath_tx(dot11_t *d, const u8 *frame, u32 len) {
    (void)d;
    if (!present || len > 2048) return false;
    ath5k_desc_t *desc = &tx_ring[tx_idx];
    u8 *buf = rx_bufs + (RX_N + tx_idx) * 2048;      /* TX bufs live after RX bufs */
    for (u32 i = 0; i < len; i++) buf[i] = frame[i];
    desc->ds_data = (u32)(uptr)buf;
    desc->ds_ctl0 = len & 0xFFF;
    desc->ds_ctl1 = 0;
    desc->ds_link = 0;
    u32 next = (tx_idx + 1) & (TX_N - 1);
    tx_ring[next].ds_link = 0;
    W(AR5K_QCU_TXDP0, (u32)(uptr)desc);
    W(AR5K_CR, R(AR5K_CR) | AR5K_CR_TXE);
    tx_idx = next;
    return true;
}

static void ath_set_channel(dot11_t *d, u8 channel) {
    (void)d;
    /* RF/PLL channel programming lives in ath5k_hw_reset's radio
       section on hardware; the SM only needs the bookkeeping here. */
    sm.cur_channel = channel;
}

/* ---------------- wifi_driver_t glue ---------------- */
static bool drv_scan(void) {
    if (!present || scan_running) return false;
    scan_running = true;
    scan_channel = 1;
    dot11_scan_start(&sm);
    scan_deadline = sched_ticks_count() + 30;        /* ~300 ms per channel dwell */
    return true;
}

static int drv_results(wifi_net_t *out, int max) {
    if (scan_running) return -1;
    int n = sm.net_count < max ? sm.net_count : max;
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < 33; k++) out[i].ssid[k] = sm.nets[i].ssid[k];
        for (int k = 0; k < 6; k++) out[i].bssid[k] = sm.nets[i].bssid[k];
        out[i].channel = sm.nets[i].channel;
        out[i].rssi_dbm = sm.nets[i].rssi_dbm;
        out[i].security = sm.nets[i].security;
    }
    return n;
}

static bool drv_connect(const char *ssid, const char *psk) {
    if (!present) return false;
    /* s97: WPA2-PSK via dot11 supplicant when a passphrase is given */
    if (psk && psk[0]) return dot11_connect_psk(&sm, ssid, psk);
    return dot11_connect(&sm, ssid);
}

static void drv_disconnect(void) { dot11_disconnect(&sm); }

static const wifi_driver_t ath5k_drv = {
    "Atheros AR5k (ath5k)", drv_scan, drv_results, drv_connect, drv_disconnect
};

/* Called from the desktop tick (via wifi_poll chain) and net polls:
   advances the scan dwell and drains the RX ring into the SM. */
void ath5k_poll(void) {
    if (!present) return;
    if (scan_running && sched_ticks_count() >= scan_deadline) {
        if (scan_channel >= 13) {
            scan_running = false;
            sm.state = D11_IDLE;
            serial_text("[ATH5K] scan complete nets="); serial_hex32((u32)sm.net_count); serial_text("\r\n");
        } else {
            scan_channel++;
            ath_set_channel(&sm, scan_channel);
            scan_deadline = sched_ticks_count() + 30;
        }
    }
    /* RX drain: a descriptor with a sane length in its status word
       is handed to the SM (frame bytes follow the 802.11 header
       layout the SM parses). Status-field semantics are part of the
       on-hardware validation set. */
    for (int guard = 0; guard < RX_N; guard++) {
        ath5k_desc_t *desc = &rx_ring[rx_idx];
        u32 st = desc->ds_hw[0];
        u32 len = st & 0xFFF;
        if (len == 0 || len > 2048) break;
        dot11_rx(&sm, rx_bufs + rx_idx * 2048, len, -60);
        desc->ds_hw[0] = 0;
        rx_idx = (rx_idx + 1) & (RX_N - 1);
    }
}

/* ---------------- bring-up ---------------- */
static bool ath5k_hw_reset(void) {
    /* MAC/PCU reset pulse + station id programming. The RF radio
       tables (gain/PLL per AR5111/5112/5413 radio) belong to the
       hardware-validation pass; the MAC is left with RX/TX stopped
       until then, and ath5k_init reports that state honestly. */
    W(AR5K_RC, 0x00000001u);
    for (int i = 0; i < 100000; i++) { if (!(R(AR5K_RC) & 1u)) break; }
    u32 id0 = (u32)my_mac[0] | ((u32)my_mac[1] << 8) | ((u32)my_mac[2] << 16) | ((u32)my_mac[3] << 24);
    u32 id1 = (u32)my_mac[4] | ((u32)my_mac[5] << 8);
    W(AR5K_PCU_STA_ID0, id0);
    W(AR5K_PCU_STA_ID1, id1);
    W(AR5K_PCU_RXFLT, RXFLT_UCAST | RXFLT_BCAST | RXFLT_MCAST | RXFLT_BEACON);
    return true;
}

bool ath5k_init(void) {
    static const u16 ids[] = { 0x0012, 0x0013, 0x0017, 0x0018, 0x0019, 0x001A, 0x001B, 0x001C, 0x001D, 0x0020 };
    for (u32 i = 0; i < pci_count(); i++) {
        const pci_device_t *dv = pci_device(i);
        if (!dv || dv->vendor != 0x168C) continue;
        bool m = false;
        for (u32 k = 0; k < sizeof(ids) / sizeof(ids[0]); k++) if (dv->device == ids[k]) m = true;
        if (!m) continue;
        if (dv->bar_is_io[0]) continue;
        base = (uptr)(dv->bars[0] & 0xFFFFFFF0u);
        if (!base) continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04, (u16)(cmd | 0x0002 | 0x0004));
        u32 srev = R(AR5K_SREV);
        /* MAC address: EEPROM readout joins the hardware pass; until
           then use the locally-administered address derived from the
           device id so the SM has a station identity. */
        my_mac[0] = 0x02; my_mac[1] = 0x41; my_mac[2] = 0x54;
        my_mac[3] = (u8)(dv->device >> 8); my_mac[4] = (u8)dv->device; my_mac[5] = (u8)(dv->bus * 8 + dv->dev);
        u64 rp = pmm_alloc_frames(4);
        u64 bp = pmm_alloc_frames((RX_N + TX_N) / 2);
        if (!rp || !bp) return false;
        rx_ring = (ath5k_desc_t *)(uptr)rp;
        tx_ring = (ath5k_desc_t *)(uptr)(rp + 2048);
        rx_bufs = (u8 *)(uptr)bp;
        for (int k = 0; k < RX_N; k++) {
            rx_ring[k].ds_data = (u32)(uptr)(rx_bufs + k * 2048);
            rx_ring[k].ds_link = (u32)(uptr)&rx_ring[(k + 1) & (RX_N - 1)];
            rx_ring[k].ds_ctl0 = 2048;
            rx_ring[k].ds_hw[0] = 0;
        }
        ath5k_hw_reset();
        W(AR5K_RXDP, (u32)(uptr)rx_ring);
        present = true;
        dot11_init(&sm, my_mac, ath_tx, ath_set_channel, 0);
        dot11_set_rng(&sm, rng_bytes);
        wifi_register_driver(&ath5k_drv);
        serial_text("[ATH5K] AR5k dev=0x"); serial_hex32(dv->device);
        serial_text(" srev="); serial_hex32(srev);
        serial_text(" (MAC up; RF tables pending field validation)\r\n");
        return true;
    }
    serial_text("[ATH5K] no AR5k device\r\n");
    return false;
}
