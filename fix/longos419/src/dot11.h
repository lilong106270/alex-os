#ifndef DOT11_H
#define DOT11_H
#include "types.h"
/* O40 (gap-audit P0): pure 802.11 soft-MAC core for the AR5k driver.
   No hardware access: frame builders/parsers and the management
   state machine, driven by the chipset driver through callbacks.
   Host-testable (tools/test_wifi_host.c). Open networks only;
   WPA/WPA2 supplicant is a follow-on (reported honestly upstream). */

typedef struct {
    char ssid[33];
    u8   bssid[6];
    u8   channel;
    int  rssi_dbm;
    u8   security;       /* 0 open, 1 WPA/WPA2, 2 WPA3 */
} dot11_net_t;

typedef struct dot11 dot11_t;
struct dot11 {
    u8  mac[6];
    /* driver callbacks */
    bool (*tx)(dot11_t *d, const u8 *frame, u32 len);   /* raw frame out */
    void (*set_channel)(dot11_t *d, u8 channel);
    void *hw;                                            /* driver-private */
    /* state */
    int state;               /* D11_* */
    dot11_net_t nets[24];
    int net_count;
    u8  cur_channel;
    u8  target_bssid[6];
    char target_ssid[33];
    int assoc_status;        /* -1 pending, 0 ok, >0 802.11 status code */
    u16 aid;
    u8  assoc_bssid[6];
    u8  assoc_channel;
    /* s97 wpa2 supplicant state */
    void (*rng)(u8 *out, u32 n);
    bool secured;            /* target network needs WPA2-PSK */
    bool keys_installed;
    u8  pmk[32];
    u8  ptk[64];
    u8  gtk[32];
    u32 gtk_len;
    u8  snonce[32];
    u64 replay;
    u64 tx_pn;
    u64 rx_pn;
};

enum { D11_IDLE = 0, D11_SCANNING, D11_AUTH, D11_ASSOC, D11_ONLINE };

void dot11_init(dot11_t *d, const u8 mac[6],
                bool (*tx)(dot11_t *, const u8 *, u32),
                void (*set_channel)(dot11_t *, u8), void *hw);
void dot11_scan_start(dot11_t *d);
int  dot11_scan_done(dot11_t *d);            /* channels swept? (driver polls) */
void dot11_rx(dot11_t *d, const u8 *frame, u32 len, int rssi_dbm);
bool dot11_connect(dot11_t *d, const char *ssid);   /* open networks */
void dot11_set_rng(dot11_t *d, void (*rng)(u8 *out, u32 n));
bool dot11_connect_psk(dot11_t *d, const char *ssid, const char *psk);
void dot11_disconnect(dot11_t *d);
/* data path: wrap an ethernet payload (LLC/SNAP) for the AP, and
   unwrap a received data frame back to ethernet form. */
u32  dot11_encap(dot11_t *d, const u8 *da, const u8 *eth_payload, u32 len, u16 ethertype, u8 *out, u32 cap);
long dot11_decap(dot11_t *d, const u8 *frame, u32 len, u8 *out, u32 cap, u16 *ethertype);
#endif
