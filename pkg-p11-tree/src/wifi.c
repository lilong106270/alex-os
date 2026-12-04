/* O31: Wi-Fi subsystem — see wifi.h. PCI detection recognises the
 * common wireless vendors and the 02/80 class (Network controller /
 * Other network controller, where Wi-Fi silicon normally lives).
 * Everything above the driver line is real: state machine, scan
 * lifecycle, result cache. Below the line, nothing is faked — with
 * no registered driver, scan/connect return "unavailable". */
#include "wifi.h"
#include "serial.h"

static int state = WIFI_ABSENT;
static const wifi_driver_t *drv;
static u16 found_vendor, found_device;
static wifi_net_t cache[16];
static int cache_count = -1;             /* -1: no completed scan */
static bool scan_active;

/* PCI config access (same helpers as hda.c — the port must go through
 * a variable: a literal "Nd" immediate overflows imm8 for 0xCF8). */
static inline void outl_(u16 p, u32 v) { __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u32 inl_(u16 p) { u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static u32 pcfg(u8 bus, u8 dev, u8 fn, u8 off) {
    outl_(0xCF8, 0x80000000u | ((u32)bus << 16) | ((u32)dev << 11) | ((u32)fn << 8) | (off & 0xFC));
    return inl_(0xCFC);
}

static bool is_wifi_vendor(u16 v) {
    return v == 0x8086 || v == 0x14E4 || v == 0x168C || v == 0x17CB ||
           v == 0x10EC || v == 0x14C3 || v == 0x1814 || v == 0x1AEF;
}
static const char *vendor_name(u16 v) {
    switch (v) {
    case 0x8086: return "Intel";
    case 0x14E4: return "Broadcom";
    case 0x168C: return "Qualcomm Atheros";
    case 0x17CB: return "Qualcomm";
    case 0x10EC: return "Realtek";
    case 0x14C3: return "MediaTek";
    case 0x1814: return "Ralink";
    default: return "Unknown";
    }
}

void wifi_init(void) {
    state = WIFI_ABSENT; drv = 0; scan_active = false; cache_count = -1;
    for (u32 bus = 0; bus < 8; bus++)
        for (u32 dev = 0; dev < 32; dev++) {
            u32 id = pcfg((u8)bus, (u8)dev, 0, 0);
            u16 ven = (u16)id, dv = (u16)(id >> 16);
            if (ven == 0xFFFF || ven == 0) continue;
            u32 cls = pcfg((u8)bus, (u8)dev, 0, 8);
            u8 base = (u8)(cls >> 24), sub = (u8)(cls >> 16);
            bool net_other = base == 0x02 && sub == 0x80;
            bool net_wireless_class = base == 0x02 && sub == 0x8D;
            if ((net_other || net_wireless_class) && is_wifi_vendor(ven)) {
                found_vendor = ven; found_device = dv;
                state = WIFI_UNSUPPORTED;
                serial_text("[WIFI] device "); serial_text(vendor_name(ven));
                serial_text(" "); serial_hex32(ven); serial_text(":"); serial_hex32(dv);
                serial_text(" (no driver yet)\r\n");
                return;
            }
            /* Multifunction devices: check function 1..7 headers too. */
            u32 hdr = pcfg((u8)bus, (u8)dev, 0, 0x0C);
            if (hdr & 0x00800000u) {
                for (u32 fn = 1; fn < 8; fn++) {
                    u32 idf = pcfg((u8)bus, (u8)dev, (u8)fn, 0);
                    u16 vf = (u16)idf, df = (u16)(idf >> 16);
                    if (vf == 0xFFFF || vf == 0) continue;
                    u32 clsf = pcfg((u8)bus, (u8)dev, (u8)fn, 8);
                    u8 bf = (u8)(clsf >> 24), sf = (u8)(clsf >> 16);
                    if (((bf == 0x02 && sf == 0x80) || (bf == 0x02 && sf == 0x8D)) && is_wifi_vendor(vf)) {
                        found_vendor = vf; found_device = df;
                        state = WIFI_UNSUPPORTED;
                        serial_text("[WIFI] device "); serial_text(vendor_name(vf));
                        serial_text(" "); serial_hex32(vf); serial_text(":"); serial_hex32(df);
                        serial_text(" (no driver yet)\r\n");
                        return;
                    }
                }
            }
        }
    serial_text("[WIFI] state=absent (no wireless device)\r\n");
}

int wifi_state(void) { return state; }

const char *wifi_state_name(void) {
    switch (state) {
    case WIFI_ABSENT: return "absent";
    case WIFI_UNSUPPORTED: return "unsupported";
    case WIFI_OFF: return "off";
    case WIFI_IDLE: return "idle";
    case WIFI_SCANNING: return "scanning";
    case WIFI_CONNECTING: return "connecting";
    case WIFI_CONNECTED: return "connected";
    }
    return "?";
}

static u32 cats_(char *b, u32 n, const char *s) { while (*s) b[n++] = *s++; b[n] = 0; return n; }
static u32 catx_(char *b, u32 n, u32 v) {
    static const char *H = "0123456789ABCDEF";
    for (int sh = 12; sh >= 0; sh -= 4) b[n++] = H[(v >> sh) & 15];
    b[n] = 0; return n;
}

void wifi_device_str(char *buf, u32 cap) {
    if (state != WIFI_UNSUPPORTED || cap < 16) { if (cap) buf[0] = 0; return; }
    u32 n = 0;
    n = cats_(buf, n, vendor_name(found_vendor)); buf[n++] = ' ';
    n = catx_(buf, n, found_vendor); buf[n++] = ':';
    n = catx_(buf, n, found_device);
    n = cats_(buf, n, " (no driver)");
    buf[n] = 0;
}

void wifi_register_driver(const wifi_driver_t *d) {
    drv = d;
    if (state == WIFI_ABSENT || state == WIFI_UNSUPPORTED) state = WIFI_IDLE;
    serial_text("[WIFI] driver registered: "); serial_text(d->name); serial_text("\r\n");
}

bool wifi_scan(void) {
    if (!drv || (state != WIFI_IDLE && state != WIFI_CONNECTED)) return false;
    if (!drv->scan()) return false;
    state = WIFI_SCANNING; scan_active = true; cache_count = -1;
    serial_text("[WIFI] scan start\r\n");
    return true;
}

extern void ath5k_poll(void);
void wifi_poll(void) {
    ath5k_poll();
    if (!scan_active || !drv) return;
    int n = drv->results(cache, 16);
    if (n >= 0) {
        cache_count = n; scan_active = false;
        if (state == WIFI_SCANNING) state = WIFI_IDLE;
        serial_text("[WIFI] scan done n="); serial_hex32((u32)n); serial_text("\r\n");
    }
}

int wifi_results(wifi_net_t *out, int max) {
    if (cache_count < 0) return -1;
    int n = cache_count < max ? cache_count : max;
    for (int i = 0; i < n; i++) out[i] = cache[i];
    return n;
}

bool wifi_connect(const char *ssid, const char *psk) {
    if (!drv || state != WIFI_IDLE) return false;
    if (!drv->connect(ssid, psk)) return false;
    state = WIFI_CONNECTING;
    return true;
}

void wifi_summary(char *buf, u32 cap) {
    if (cap < 8) { if (cap) buf[0] = 0; return; }
    u32 n = 0;
    n = cats_(buf, n, "Wi-Fi: ");
    n = cats_(buf, n, wifi_state_name());
    if (state == WIFI_UNSUPPORTED) {
        buf[n++] = ' '; buf[n] = 0;
        char db[48]; wifi_device_str(db, sizeof db);
        n = cats_(buf, n, db);
    }
    buf[n] = 0;
    (void)cap;
}
