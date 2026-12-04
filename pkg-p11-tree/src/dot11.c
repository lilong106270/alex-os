/* dot11.c - 802.11 soft-MAC core (see dot11.h). Management frames:
   probe request/response, beacon, open-system authentication,
   association. Data: ToDS/FromDS with LLC/SNAP. All multi-byte
   fields little-endian on the wire. */
#include "dot11.h"

static void cpy(u8 *dst, const void *src, u32 n) { const u8 *s = (const u8 *)src; for (u32 i = 0; i < n; i++) dst[i] = s[i]; }
static void set(u8 *dst, u8 v, u32 n) { for (u32 i = 0; i < n; i++) dst[i] = v; }
static int slen_(const char *s) { int n = 0; while (s[n]) n++; return n; }
static bool mac_eq(const u8 *a, const u8 *b) { for (int i = 0; i < 6; i++) if (a[i] != b[i]) return false; return true; }
static u16 rd16(const u8 *p) { return (u16)(p[0] | (p[1] << 8)); }
static void wr16(u8 *p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }

/* mgmt header: fc(2) dur(2) addr1 addr2 addr3 seq(2) = 24 bytes */
static u32 mgmt_hdr(u8 *out, u8 subtype, const u8 *da, const u8 *sa, const u8 *bssid) {
    out[0] = (u8)(subtype << 4); out[1] = 0;
    wr16(out + 2, 0);
    cpy(out + 4, da, 6); cpy(out + 10, sa, 6); cpy(out + 16, bssid, 6);
    wr16(out + 22, 0);
    return 24;
}

static u32 ie_ssid(u8 *out, const char *ssid) {
    int n = slen_(ssid);
    out[0] = 0; out[1] = (u8)n;
    for (int i = 0; i < n; i++) out[2 + i] = (u8)ssid[i];
    return (u32)(2 + n);
}
static u32 ie_rates(u8 *out) {   /* 1,2,5.5,11 + OFDM set, basic marked */
    static const u8 r[8] = { 0x82, 0x84, 0x8B, 0x96, 0x0C, 0x12, 0x18, 0x24 };
    out[0] = 1; out[1] = 8;
    cpy(out + 2, r, 8);
    return 10;
}

void dot11_init(dot11_t *d, const u8 mac[6],
                bool (*tx)(dot11_t *, const u8 *, u32),
                void (*set_channel)(dot11_t *, u8), void *hw) {
    set((u8 *)d, 0, sizeof(*d));
    cpy(d->mac, mac, 6);
    d->tx = tx; d->set_channel = set_channel; d->hw = hw;
    d->state = D11_IDLE;
    d->assoc_status = -1;
}

void dot11_scan_start(dot11_t *d) {
    d->net_count = 0;
    d->state = D11_SCANNING;
    d->cur_channel = 1;
    d->set_channel(d, 1);
    /* broadcast probe request with wildcard SSID */
    u8 f[64];
    static const u8 bc[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    u32 n = mgmt_hdr(f, 4, bc, d->mac, bc);
    n += ie_ssid(f + n, "");
    n += ie_rates(f + n);
    d->tx(d, f, n);
}

/* The driver advances channels as dwell timers expire; the SM tracks
   the sweep through this call from dot11_rx bookkeeping: when the
   driver reports channel 13 probed, scanning is complete. Here the
   driver calls set_channel itself per its dwell schedule and marks
   completion by calling dot11_scan_done's companion below. */
int dot11_scan_done(dot11_t *d) { return d->state != D11_SCANNING; }

static void note_net(dot11_t *d, const u8 *f, u32 len, int rssi) {
    /* beacon (8) / probe response (10): fixed params 12 B after hdr */
    if (len < 36) return;
    const u8 *bssid = f + 16;
    u16 capab = rd16(f + 34);
    char ssid[33]; int ssid_len = -1;
    u8 channel = d->cur_channel;
    u8 security = (capab & 0x0010) ? 1 : 0;    /* privacy bit: at least WEP-era security */
    bool rsn = false, wpa = false;
    u32 o = 36;
    while (o + 2 <= len) {
        u8 id = f[o], il = f[o + 1];
        if (o + 2 + il > len) break;
        const u8 *v = f + o + 2;
        if (id == 0 && il <= 32) { for (int i = 0; i < il; i++) ssid[i] = (char)v[i]; ssid_len = il; }
        else if (id == 3 && il >= 1) channel = v[0];
        else if (id == 48) rsn = true;
        else if (id == 221 && il >= 4 && v[0] == 0x00 && v[1] == 0x50 && v[2] == 0xF2 && v[3] == 0x01) wpa = true;
        o += 2 + il;
    }
    if (ssid_len < 0) return;
    ssid[ssid_len] = 0;
    if (rsn) security = 1;                     /* WPA2 (RSN); WPA3-only SAE is indistinguishable here, refine on field data */
    else if (wpa) security = 1;
    for (int i = 0; i < d->net_count; i++) {
        if (mac_eq(d->nets[i].bssid, bssid)) {
            if (rssi > d->nets[i].rssi_dbm) d->nets[i].rssi_dbm = rssi;
            return;
        }
    }
    if (d->net_count >= 24) return;
    dot11_net_t *n = &d->nets[d->net_count++];
    for (int i = 0; i < 33; i++) n->ssid[i] = ssid[i];
    cpy(n->bssid, bssid, 6);
    n->channel = channel; n->rssi_dbm = rssi; n->security = security;
}

static void send_auth(dot11_t *d) {
    u8 f[64];
    u32 n = mgmt_hdr(f, 11, d->target_bssid, d->mac, d->target_bssid);
    wr16(f + n, 0); wr16(f + n + 2, 1); wr16(f + n + 4, 0);   /* open, seq 1, status 0 */
    d->tx(d, f, n + 6);
    d->state = D11_AUTH;
}

static void send_assoc(dot11_t *d) {
    u8 f[128];
    u32 n = mgmt_hdr(f, 0, d->target_bssid, d->mac, d->target_bssid);
    wr16(f + n, 0x0001);          /* capability: ESS */
    wr16(f + n + 2, 10);          /* listen interval */
    n += 4;
    n += ie_ssid(f + n, d->target_ssid);
    n += ie_rates(f + n);
    d->tx(d, f, n);
    d->state = D11_ASSOC;
}

bool dot11_connect(dot11_t *d, const char *ssid) {
    for (int i = 0; i < d->net_count; i++) {
        if (slen_(d->nets[i].ssid) == slen_(ssid)) {
            bool same = true;
            for (int k = 0; ssid[k]; k++) if (d->nets[i].ssid[k] != ssid[k]) same = false;
            if (!same) continue;
            if (d->nets[i].security != 0) return false;   /* secured: needs the supplicant (follow-on) */
            cpy(d->target_bssid, d->nets[i].bssid, 6);
            for (int k = 0; k < 33; k++) d->target_ssid[k] = ssid[k];
            d->assoc_channel = d->nets[i].channel;
            d->assoc_status = -1;
            d->set_channel(d, d->assoc_channel);
            send_auth(d);
            return true;
        }
    }
    return false;
}

void dot11_disconnect(dot11_t *d) {
    if (d->state == D11_ONLINE) {
        u8 f[64];
        u32 n = mgmt_hdr(f, 10, d->assoc_bssid, d->mac, d->assoc_bssid);  /* subtype 10 = disassoc */
        f[0] = (u8)(10 << 4);
        wr16(f + n, 8);              /* reason: leaving */
        d->tx(d, f, n + 2);
    }
    d->state = D11_IDLE;
    d->assoc_status = -1;
}

void dot11_rx(dot11_t *d, const u8 *f, u32 len, int rssi) {
    if (len < 24) return;
    u8 type = (f[0] >> 2) & 3, subtype = (f[0] >> 4) & 0xF;
    if (type == 0) {                                   /* management */
        if (subtype == 8 || subtype == 5) {            /* beacon / probe resp */
            if (d->state == D11_SCANNING) note_net(d, f, len, rssi);
            return;
        }
        if (subtype == 11 && d->state == D11_AUTH) {   /* auth response */
            if (len < 30) return;
            u16 status = rd16(f + 28);
            if (status != 0) { d->assoc_status = (int)status; d->state = D11_IDLE; return; }
            send_assoc(d);
            return;
        }
        if ((subtype == 1) && d->state == D11_ASSOC) { /* assoc response */
            if (len < 30) return;
            u16 status = rd16(f + 26);
            d->assoc_status = (int)status;
            if (status == 0) {
                d->aid = rd16(f + 28) & 0x3FFF;
                cpy(d->assoc_bssid, d->target_bssid, 6);
                d->state = D11_ONLINE;
            } else d->state = D11_IDLE;
            return;
        }
    }
}

u32 dot11_encap(dot11_t *d, const u8 *da, const u8 *eth_payload, u32 len, u16 ethertype, u8 *out, u32 cap) {
    if (d->state != D11_ONLINE) return 0;
    if (cap < 24 + 8 + len) return 0;
    /* ToDS data: FC type=2 subtype=0, flags ToDS */
    out[0] = 0x08; out[1] = 0x01;
    wr16(out + 2, 0);
    cpy(out + 4, d->assoc_bssid, 6);          /* addr1 = BSSID (ToDS) */
    cpy(out + 10, d->mac, 6);                 /* addr2 = SA */
    cpy(out + 16, da, 6);                     /* addr3 = final destination */
    wr16(out + 22, 0);
    u8 *llc = out + 24;
    llc[0] = 0xAA; llc[1] = 0xAA; llc[2] = 0x03; llc[3] = 0; llc[4] = 0; llc[5] = 0;
    llc[6] = (u8)(ethertype >> 8); llc[7] = (u8)ethertype;
    cpy(out + 32, eth_payload, len);
    return 32 + len;
}

long dot11_decap(dot11_t *d, const u8 *f, u32 len, u8 *out, u32 cap, u16 *ethertype) {
    if (len < 32) return -1;
    u8 type = (f[0] >> 2) & 3;
    if (type != 2) return -1;
    bool fromds = (f[1] & 0x02) != 0;
    if (!fromds) return -1;
    const u8 *llc = f + 24;
    if (!(llc[0] == 0xAA && llc[1] == 0xAA && llc[2] == 0x03)) return -1;
    *ethertype = (u16)((llc[6] << 8) | llc[7]);
    u32 n = len - 32;
    if (n > cap) n = cap;
    cpy(out, f + 32, n);
    (void)d;
    return (long)n;
}
