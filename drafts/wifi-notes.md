# O31 design notes — Wi-Fi subsystem framework

User's standing instruction for Wi-Fi: build the subsystem and the
Settings page for real, but with no supported card the UI must say so
honestly — never fake APs or a fake signal. QEMU offers NO Wi-Fi device
at all (no 802.11 emulation in any device model), so O31 ships:
1. a `wifi` subsystem (src/wifi.c/h) with a real state machine and a
   driver-ops interface a future chipset driver registers into;
2. PCI scanning that recognises common Wi-Fi silicon (class 02/80
   Network/other, plus known Intel/Broadcom/Qualcomm/Realtek/Mediatek
   vendor IDs) and reports it as "detected, no driver yet" instead of
   ignoring it — truthful middle state;
3. a Settings Wi-Fi page (index 13) wired to the subsystem: adapter
   state, scan button (disabled-by-fact without a driver: scanning
   returns "unavailable", never fabricated results), network list
   (empty unless a driver fills it);
4. a shell command `wifi` printing the subsystem status.

## Subsystem shape (src/wifi.h)

    typedef struct {
        char ssid[33]; u8 bssid[6]; u8 channel; int rssi_dbm;
        u8 security;              /* 0 open, 1 WPA2, 2 WPA3 */
    } wifi_net_t;

    typedef struct {              /* a chipset driver fills this in */
        const char *name;
        bool (*scan)(void);                    /* async: starts a scan */
        int  (*results)(wifi_net_t*, int max); /* count or -1 scanning */
        bool (*connect)(const char *ssid, const char *psk);
        int  state;                            /* driver-owned */
    } wifi_driver_t;

States: WIFI_ABSENT (no device), WIFI_UNSUPPORTED (PCI device seen,
no driver), WIFI_OFF, WIFI_IDLE, WIFI_SCANNING, WIFI_CONNECTING,
WIFI_CONNECTED. Without a driver the subsystem sits in ABSENT or
UNSUPPORTED and every operation returns a clear "unavailable".

Chip choice for the future real driver (document, don't build):
Intel Wireless-AC 9260/AX200 class needs iwlwifi firmware + big MAC;
Realtek RTL8811/8821 USB needs firmware too. The realistic first real
target is a USB dongle with in-ROM firmware behaviour or an old
Atheros AR9271 (ath9k_htc, firmware load required as well). All deferred
until the user picks hardware / a real machine test happens.

## Settings page (index 13)

Window height must grow again: 432 -> 464 and sidebar bound 390 -> 422
gives rows up to index 13 (span ry 387..412 <= 422). Page content:
- 状态行: "未检测到无线网卡" (ABSENT) / "检测到 <vendor> — 驱动未就绪"
  (UNSUPPORTED) with the PCI vendor:device printed;
- 扫描按钮: present but reports unavailable without a driver
  (click logs "wifi scan unavailable"; no fake list);
- 网络列表: empty area with "无可用网络" only when a driver exists and
  a scan completed with zero results; otherwise the state line covers it.

Existing tests: sidebar coordinates for pages 0..12 unchanged (same
origin/pitch); only the window bottom edge moves (190+464 = 654 < 770).

## Acceptance (tools/qemu_o31_test.py)

Standard fixture (wired NIC only): BOOT_READY; shell `wifi` prints
"[WIFI] state=absent"; settings page 13 opens ("settings page 13");
page ink; scan click logs "wifi scan unavailable"; STORAGE; POWEROFF.
Plus a second QEMU config with a PCI passthrough placeholder? No Wi-Fi
device exists to add — the UNSUPPORTED branch gets a host-side unit
test instead: compile wifi.c with a fake PCI table containing an
Intel vendor/device and assert state=unsupported + the formatted name.

## Boundaries for the report
- No 802.11 frames are sent or received; no chipset driver yet.
- The framework's scan/connect API is implemented and host-tested with
  a mock driver so the page mechanics (list rendering, states) are
  real code paths, not stubs wired to nothing.
