/* O31 host test: wifi.c state machine with a mock chipset driver.
 * wifi_init() (PCI probing) is not called here — port I/O needs the
 * kernel; the QEMU run covers the ABSENT path end to end. This test
 * verifies registration, scan lifecycle + result caching, connect
 * gating, and the honest "unavailable" answers with no driver. */
#include <stdio.h>
#include <string.h>
#include "../src/types.h"
#include "../src/wifi.h"

void serial_text(const char *s) { fputs(s, stdout); }
/* O40 coupled wifi_poll() to the AR5k backend poll; on host there is
   no hardware, so the hook is a no-op stub (this test exercises the
   framework state machine via the mock driver below). */
void ath5k_poll(void) {}
void serial_hex32(u32 v) { printf("%08x", v); }

/* s97 wifi enumeration test: fake pci list with one Intel 7260
 * (Chromebook 3 silicon, class 02/80) plus an e1000 that must not
 * be mistaken for wireless. */
#include "../src/pci.h"
static const pci_device_t fake_pci[2] = {
    { .bus = 0, .dev = 25, .func = 0, .vendor = 0x8086, .device = 0x100E,
      .class_code = 0x02, .subclass = 0x00 },
    { .bus = 3, .dev = 0, .func = 0, .vendor = 0x8086, .device = 0x095A,
      .class_code = 0x02, .subclass = 0x80 },
};
u32 pci_count(void) { return 2; }
const pci_device_t *pci_device(u32 i) { return i < 2 ? &fake_pci[i] : 0; }

static int scan_calls, connect_calls;
static bool mock_scan(void) { scan_calls++; return true; }
static int mock_results(wifi_net_t *out, int max) {
    if (scan_calls == 0) return -1;
    static const wifi_net_t nets[2] = {
        { "HomeNet", {0x11,0x22,0x33,0x44,0x55,0x66}, 6, -52, 1 },
        { "Cafe",    {0xAA,0xBB,0xCC,0xDD,0xEE,0xFF}, 11, -71, 0 },
    };
    int n = max < 2 ? max : 2;
    for (int i = 0; i < n; i++) out[i] = nets[i];
    return n;
}
static bool mock_connect(const char *ssid, const char *psk) {
    (void)ssid; (void)psk; connect_calls++; return true;
}
static void mock_disconnect(void) {}
static const wifi_driver_t mock = { "mock-wifi", mock_scan, mock_results, mock_connect, mock_disconnect };

static int fails;
#define CHECK(name, cond) do { int _c = (cond) ? 1 : 0; printf("%-22s %s\n", name, _c ? "ok" : "FAIL"); if (!_c) fails++; } while (0)

int main(void) {
    /* No driver: everything unavailable, state absent (init default). */
    CHECK("no-driver scan false", !wifi_scan());
    wifi_net_t out[4];
    CHECK("no-driver results -1", wifi_results(out, 4) == -1);
    CHECK("no-driver connect", !wifi_connect("x", "y"));
    CHECK("state absent", wifi_state() == WIFI_ABSENT);
    char sum[96]; wifi_summary(sum, sizeof sum);
    CHECK("summary absent", strcmp(sum, "Wi-Fi: absent") == 0);

    wifi_init();
    CHECK("7260 unsupported", wifi_state() == WIFI_UNSUPPORTED);
    char devstr[64]; wifi_device_str(devstr, sizeof devstr);
    CHECK("7260 named", strstr(devstr, "Intel Wireless 7260") != NULL &&
          strstr(devstr, "095A") != NULL);

    wifi_register_driver(&mock);
    CHECK("state idle", wifi_state() == WIFI_IDLE);
    CHECK("scan starts", wifi_scan());
    CHECK("state scanning", wifi_state() == WIFI_SCANNING);
    wifi_poll();
    CHECK("state idle again", wifi_state() == WIFI_IDLE);
    CHECK("results 2", wifi_results(out, 4) == 2);
    CHECK("ssid parsed", strcmp(out[0].ssid, "HomeNet") == 0 && out[0].channel == 6 && out[0].rssi_dbm == -52);
    CHECK("connect ok", wifi_connect("HomeNet", "secret"));
    CHECK("state connecting", wifi_state() == WIFI_CONNECTING);
    CHECK("connect calls", connect_calls == 1);
    printf(fails ? "WIFI HOST TEST: FAIL (%d)\n" : "WIFI HOST TEST: PASS\n", fails);
    return fails != 0;
}
