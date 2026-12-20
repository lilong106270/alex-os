#ifndef LONGOS_DEVICE_H
#define LONGOS_DEVICE_H
#include "types.h"
typedef enum { DEV_BUS_PCI=1, DEV_BUS_USB=2, DEV_BUS_BLOCK=3 } dev_bus_t;
typedef enum { DEV_CLASS_HOST=1, DEV_CLASS_INPUT=2, DEV_CLASS_STORAGE=3, DEV_CLASS_NETWORK=4 } dev_class_t; /* s99 P7 */
typedef struct device device_t; typedef struct driver driver_t;
struct driver { const char *name; bool (*probe)(device_t*); bool (*start)(device_t*); void (*stop)(device_t*); };
struct device { u32 id; u8 pci_bus,pci_dev,pci_func; dev_bus_t bus; dev_class_t class_id; u16 vendor_id,device_id; u8 class_code,subclass,prog_if; u64 mmio_base,mmio_size; void *driver_data; driver_t *driver; };
void device_init(void); bool device_register(device_t*); bool driver_register(driver_t*); u32 device_count(void); const device_t*device_get(u32);
#endif
