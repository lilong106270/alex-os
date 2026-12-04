/* O31: Wi-Fi subsystem framework.
 * A real state machine + driver-ops interface; a chipset driver
 * registers wifi_driver_t and the subsystem drives scan/connect
 * through it. With no driver the subsystem reports the truth:
 * ABSENT (no wireless silicon found) or UNSUPPORTED (PCI device
 * recognised, no driver yet). No fake APs, ever. */
#ifndef LONGOS_WIFI_H
#define LONGOS_WIFI_H
#include "types.h"

enum {
    WIFI_ABSENT = 0,     /* no wireless device found */
    WIFI_UNSUPPORTED,    /* device found, no driver registered */
    WIFI_OFF,
    WIFI_IDLE,
    WIFI_SCANNING,
    WIFI_CONNECTING,
    WIFI_CONNECTED
};

typedef struct {
    char ssid[33];
    u8   bssid[6];
    u8   channel;
    int  rssi_dbm;
    u8   security;       /* 0 open, 1 WPA/WPA2, 2 WPA3 */
} wifi_net_t;

typedef struct {
    const char *name;
    bool (*scan)(void);                       /* start an async scan */
    int  (*results)(wifi_net_t *out, int max);/* >=0 count, -1 busy */
    bool (*connect)(const char *ssid, const char *psk);
    void (*disconnect)(void);
} wifi_driver_t;

void wifi_init(void);                    /* PCI scan for wireless silicon */
int  wifi_state(void);
const char *wifi_state_name(void);       /* "absent" / "unsupported" / ... */
void wifi_device_str(char *buf, u32 cap);/* "Intel 8086:2723 (no driver)" or "" */
void wifi_register_driver(const wifi_driver_t *drv);
bool wifi_scan(void);                    /* false: unavailable */
int  wifi_results(wifi_net_t *out, int max);
bool wifi_connect(const char *ssid, const char *psk);
void wifi_poll(void);
void wifi_summary(char *buf, u32 cap);   /* System Monitor line */

#endif
