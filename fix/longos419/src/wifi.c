/* O31: Wi-Fi subsystem — see wifi.h. PCI detection recognises the
 * common wireless vendors and the 02/80 class (Network controller /
 * Other network controller, where Wi-Fi silicon normally lives).
 * Everything above the driver line is real: state machine, scan
 * lifecycle, result cache. Below the line, nothing is faked — with
 * no registered driver, scan/connect return "unavailable". */
#include "wifi.h"
#include "serial.h"
#include "pci.h"
#include "device.h" /* s99 P7 */

static int state = WIFI_ABSENT;
static const wifi_driver_t *drv;
static u16 found_vendor, found_device;
static wifi_net_t cache[16];
static int cache_count = -1;             /* -1: no completed scan */
static bool scan_active;

/* s97 wifi enumeration: probe through the pci device list (all
 * buses, multifunction included) instead of a private bus<8 scan. */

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

/* Known wireless silicon, named for honest reporting. The driver
 * column of the breadth report (results/p7-wifi-driver-breadth.md)
 * says which of these have any driver path; naming is not support. */
static const char *chip_name(u16 ven, u16 dv) {
    static const struct { u16 ven, dv; const char *name; } chips[] = {
        { 0x8086, 0x095A, "Intel Wireless 7260" },
        { 0x8086, 0x095B, "Intel Wireless 7260" },
        { 0x8086, 0x08B1, "Intel Wireless 7260" },
        { 0x8086, 0x08B2, "Intel Wireless 7260" },
        { 0x8086, 0x24F3, "Intel Wireless 8260" },
        { 0x8086, 0x24FD, "Intel Wireless 8265" },
        { 0x8086, 0x31DC, "Intel Wireless 9560" },
        { 0x8086, 0x2723, "Intel Wi-Fi 6 AX200" },
        { 0x8086, 0x2725, "Intel Wi-Fi 6E AX210" },
        { 0x8086, 0x43F0, "Intel Wi-Fi 6 AX201" },
        { 0x8086, 0xA0F0, "Intel Wi-Fi 6 AX201" },
        { 0x168C, 0x002B, "Atheros AR9285" },
        { 0x168C, 0x0032, "Atheros AR9485" },
        { 0x168C, 0x0036, "Atheros AR9565" },
        { 0x168C, 0x0034, "Atheros AR9462" },
        { 0x168C, 0x003C, "Qualcomm QCA6174" },
        { 0x10EC, 0xB822, "Realtek RTL8822BE" },
        { 0x10EC, 0xC821, "Realtek RTL8821CE" },
        { 0x10EC, 0x8852, "Realtek RTL8852AE" },
        { 0x14E4, 0x43A0, "Broadcom BCM4360" },
        { 0x14E4, 0x43BA, "Broadcom BCM4350" },
        { 0x14C3, 0x7961, "MediaTek MT7921" },
        { 0x14C3, 0x0616, "MediaTek MT7615" },
    };
    for (u32 i = 0; i < sizeof(chips) / sizeof(chips[0]); i++)
        if (chips[i].ven == ven && chips[i].dv == dv) return chips[i].name;
    return 0;
}

void wifi_init(void) {
    state = WIFI_ABSENT; drv = 0; scan_active = false; cache_count = -1;
    for (u32 i = 0; i < pci_count(); i++) {
        const pci_device_t *dv = pci_device(i);
        if (!dv) continue;
        bool net_other = dv->class_code == 0x02 && dv->subclass == 0x80;
        bool net_wireless_class = dv->class_code == 0x02 && dv->subclass == 0x8D;
        if ((net_other || net_wireless_class) && is_wifi_vendor(dv->vendor)) {
            found_vendor = dv->vendor; found_device = dv->device;
            state = WIFI_UNSUPPORTED;
            const char *chip = chip_name(found_vendor, found_device);
            serial_text("[WIFI] device ");
            serial_text(chip ? chip : vendor_name(found_vendor));
            serial_text(" "); serial_hex32(found_vendor);
            serial_text(":"); serial_hex32(found_device);
            serial_text(" (no driver yet)\r\n");
            return;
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
    const char *chip = chip_name(found_vendor, found_device);
    n = cats_(buf, n, chip ? chip : vendor_name(found_vendor)); buf[n++] = ' ';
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

/* s99 P7: device/driver framework binding. Probe recognises the
   wireless vendors at network class 02/80; binding only records
   the association (enumeration/init stay on the wifi_init path,
   no re-initialisation here). */
static bool wifi_dev_probe(device_t *d) {
    if (!d || d->bus != DEV_BUS_PCI) return false;
    if (d->class_code != 0x02) return false;
    if (!is_wifi_vendor(d->vendor_id)) return false;
    /* Realtek/Intel also make wired NICs: only claim known
       wireless silicon for those two, other vendors are
       wireless-only in practice. */
    if (chip_name(d->vendor_id, d->device_id) != 0) return true;
    /* Unknown silicon: only the wireless subclasses (02/80 other
       network, 02/8D wireless) count, so wired NICs from the same
       vendors (tg3, rtl8169, e1000) are never claimed. */
    return d->subclass == 0x80 || d->subclass == 0x8D;
}
static bool wifi_dev_start(device_t *d) {
    d->class_id = DEV_CLASS_NETWORK;
    serial_text("[DEV] wifi bind ");
    serial_hex32(d->vendor_id); serial_text(":");
    serial_hex32(d->device_id); serial_text("\r\n");
    return true;
}
driver_t wifi_driver = { "wifi", wifi_dev_probe, wifi_dev_start, 0 };
