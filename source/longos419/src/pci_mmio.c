#include "pci_mmio.h"
bool pci_bar_get(const pci_device_t*d,u8 i,u64*base,u64*size,bool*io){if(!d||i>=6||!base||!size||!io)return false;*base=d->bars[i];*size=0;*io=d->bar_is_io[i];return *base!=0;}
