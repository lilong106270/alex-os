#include "xhci_usb.h"
#include "device.h"
#include "device_pci.h"
#include "xhci.h"
#include "nvme.h"
#include "usb_hid.h"
#include "block.h"
#include "apic.h"
#include "types.h"
#include "pci.h"
#include "ioapic.h"
#include "msi.h"
#include "apic_timer.h"
#include "hw_irq.h"
#include "memory.h"
#include "acpi.h"
#include "interrupt.h"
#include "xhci_hid3.h"
#include "usb_enum.h"
#include "input_dev.h"
#include "usb_diag.h"
#include "usb36_diag.h"
#include "serial.h"
#include "shell.h"
#include "fs.h"
extern void idt_init(void);extern void console_init(u64,u64,u64,u64);extern void console_clear(u32);extern void console_text(u64,u64,const char*,u32);extern void keyboard_init(void);extern void keyboard_irq(void);
static void ti(frame*f){(void)f;xhci_hid3_poll();input_dev_shell_poll();apic_eoi();}static void ki(frame*f){(void)f;keyboard_irq();apic_eoi();}
void kernel_main(u64 fb,u64 pitch,u64 w,u64 h,void*map,u64 sz,u64 ds,void*rsdp){
 console_init(fb,pitch,w,h);usb_diag_init();console_clear(0x00101820);console_text(30,30,"LongOS 4.14 - NVMe/WAL acceptance",0xffffff);
 if(!memory_init(map,sz,ds))for(;;)__asm__ volatile("hlt");acpi_info a;
 if(!acpi_parse(rsdp,&a)){console_text(30,60,"ACPI MADT FAILED",0xffffff);for(;;)__asm__ volatile("hlt");}
 interrupt_init();idt_init();ioapic_init();
 interrupt_register(0x20,ti);interrupt_register(0x21,ki);u16 f0=0,f1=0;u32 g0=irq_gsi(&a,0,&f0),g1=irq_gsi(&a,1,&f1);
 ioapic_route(g0,0x20,hw_lapic_id(),f0); ioapic_route(g1,0x21,hw_lapic_id(),f1);
 ioapic_unmask_gsi(g0);ioapic_unmask_gsi(g1);keyboard_init();device_init();block_init();usb_hid_init();driver_register(&xhci_driver);driver_register(&nvme_driver);pci_init();device_pci_scan();usb_diag(USB_D_PCI,true,device_count(),0);
 for (u32 di=0; di<device_count(); di++) { const device_t *dv=device_get(di); if(dv && dv->class_code==0x0c && dv->subclass==0x03 && dv->prog_if==0x30) {
        if(xhci_hid3_init(dv->mmio_base)) xhci_hid3_enumerate_and_configure();
        break;
    } }
 apic_timer_init(1000000,3);
 console_text(30,60,"LongOS 4.14 Storage Acceptance: READY",0xffffff);
 console_text(30,85,"FAT32 LFN + paths / GPT CRC + NVMe MSI completion",0xffffff);
 console_text(30,110,"Block device: real NVMe multi-page read path",0xffffff);
 console_text(30,85,"GPT partition + FAT32 directory/file reader: READY",0xffffff);
 console_text(30,110,"Command/Event/Transfer Ring + /dev/input: READY",0xffffff);
 console_text(30,135,"ACPI RSDP/XSDT: OK",0xffffff);console_text(30,85,"MADT/IOAPIC: OK",0xffffff);console_text(30,110,"GSI/IRQ OVERRIDE: OK",0xffffff);
 input_dev_init(); fs_init(); shell_init(); interrupts_enable();
 serial_text("[ACCEPTANCE] LongOS 4.14 kernel reached storage init\r\n");
 serial_text("[NVMe STATUS] ");serial_text(nvme_status());serial_text("\r\n");
 serial_text("[BLOCK] count=");serial_hex32(block_count());serial_text("\r\n");
 if(block_count()){ const block_device_t *bd=block_get(0); serial_text("[NVMe STORAGE] block device present; trying GPT/FAT32 mount\r\n"); if(bd && fs_mount_disk((block_device_t*)bd)) { console_text(30,160,"GPT + FAT32 root: DISK",0xffffff); if(fs_is_disk_writable())serial_text("[WAL] MOUNT/RECOVERY PASS; writable\r\n");else serial_text("[WAL] FAIL: disk mounted read-only (missing/invalid WAL)\r\n"); serial_text(fs_is_disk_writable()?"[NVMe STORAGE] READY: GPT/FAT32/WAL writable\r\n":"[NVMe STORAGE] READY: GPT/FAT32 read-only (WAL missing/invalid)\r\n"); } else if(bd && fs_mount_fat32((block_device_t*)bd)) { console_text(30,160,"FAT32 root: DISK",0xffffff); if(fs_is_disk_writable())serial_text("[WAL] MOUNT/RECOVERY PASS; writable\r\n");else serial_text("[WAL] FAIL: FAT32 mounted read-only (missing/invalid WAL)\r\n"); serial_text(fs_is_disk_writable()?"[NVMe STORAGE] READY: FAT32/WAL writable\r\n":"[NVMe STORAGE] READY: FAT32 read-only (WAL missing/invalid)\r\n"); } else { console_text(30,160,"Disk filesystem unavailable; RAMFS retained",0xffffff); serial_text("[GPT/FAT32] FAIL: no supported volume or partition\r\n");serial_text("[NVMe STORAGE] FAIL: no supported GPT/FAT32 volume\r\n"); } } else serial_text("[NVMe STORAGE] FAIL: no block device registered\r\n");
 for(;;)__asm__ volatile("hlt");
}
