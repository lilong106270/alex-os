/* O30: Bluetooth over a USB HCI dongle (BR/EDR).
 * Transport rides the xHCI stack: HCI commands via EP0 class control
 * transfers, HCI events via the dongle's interrupt-IN endpoint.
 * Scope: controller init (reset / BD_ADDR / version / event mask) and
 * device inquiry with a result list. No pairing, no ACL, no LE. */
#ifndef LONGOS_BT_H
#define LONGOS_BT_H
#include "types.h"
#include "usb_enum.h"

#define BT_MAX_DEV 8

bool bt_attach(usb_enum_device_t *d);   /* claims an E0/01/01 device */
void bt_poll(void);                     /* consume pending HCI events */
bool bt_present(void);
void bt_addr_str(char *buf);            /* "52:54:00:12:34:56" */
u8   bt_hci_version(void);
bool bt_scanning(void);
bool bt_start_inquiry(void);
u32  bt_dev_count(void);
void bt_dev_str(u32 i, char *buf);      /* "AA:BB:CC:DD:EE:FF  CoD 1F020C" */
void bt_summary(char *buf, u32 cap);

#endif
