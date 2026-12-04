#ifndef LONGOS_USB_MSC_H
#define LONGOS_USB_MSC_H
#include "types.h"
#include "usb_enum.h"
/* If the enumerated device exposes a Mass Storage (BOT/SCSI) interface,
   configure its bulk endpoints, probe it with SCSI commands, and register
   it as a block device. Returns true when a block device was registered. */
bool usb_msc_attach(usb_enum_device_t*d);
#endif
