#ifndef LONGOS_XHCI_H
#define LONGOS_XHCI_H
#include "device.h"
typedef struct {u64 cap_base,op_base,rt_base,db_base;u8 cap_length,slots,ports;u32 hcs1,hcs2,hcc1;u32 irq_vector;bool running;} xhci_t;
bool xhci_probe(device_t*); bool xhci_start(device_t*); void xhci_stop(device_t*); extern driver_t xhci_driver;
#endif
