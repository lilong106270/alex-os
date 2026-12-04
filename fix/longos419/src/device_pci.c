#include "device.h"
#include "device_pci.h"
#include "pci.h"
#include "pci_mmio.h"
void device_pci_scan(void){for(u32 i=0;i<pci_count();i++){const pci_device_t*p=pci_device(i);device_t d={0};d.bus=DEV_BUS_PCI;d.pci_bus=p->bus;d.pci_dev=p->dev;d.pci_func=p->func;d.vendor_id=p->vendor;d.device_id=p->device;d.class_code=p->class_code;d.subclass=p->subclass;d.prog_if=p->prog_if;bool io=false;pci_bar_get(p,0,&d.mmio_base,&d.mmio_size,&io);if(io)d.mmio_base=0;device_register(&d);}}
