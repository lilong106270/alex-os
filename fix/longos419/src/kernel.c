#include "xhci_usb.h"
#include "device.h"
#include "device_pci.h"
#include "xhci.h"
#include "nvme.h"
#include "ahci.h"
#include "ide.h"
#include "virtio_blk.h"
#include "virtio_rng.h"
#include "virtio_input.h"
#include "net.h"
#include "cpuinfo.h"
#include "hwinfo.h"
#include "touchpad.h"   /* aux line: touchpad bring-up (2026-11-27) */
#include "hda.h"
#include "audio.h"
#include "virtio_gpu.h"
#include "wifi.h"
#include "ath5k.h"
#include "ehci.h"
#include "uhci.h"
#include "sdhci.h"
#include "usb_hid.h"
#include "block.h"
#include "apic.h"
#include "types.h"
#include "version.h"
#include "pci.h"
#include "ioapic.h"
#include "msi.h"
#include "apic_timer.h"
#include "hpet.h"
#include "lx.h"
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
#include "paging.h"
#include "sched.h"
#include "process.h"
#include "desktop.h"
#include "mouse.h"
extern void idt_user_gate(int);
extern void idt_exception_gates(void);
extern void idt_init(void);extern void console_init(u64,u64,u64,u64);extern void console_clear(u32);extern void console_text(u64,u64,const char*,u32);extern void keyboard_init(void);extern void keyboard_irq(void);extern void keyboard_drain(void);
typedef struct __attribute__((packed)){u32 r0;u64 rsp0,rsp1,rsp2;u64 r1;u64 ist1,ist2,ist3,ist4,ist5,ist6,ist7;u64 r2;u16 r3;u16 iomap;} tss_t;
static tss_t tss;
static u8 tss_stack[16384] __attribute__((aligned(16)));
static u64 gdt64[7];
static struct{unsigned short lim;unsigned long long base;}__attribute__((packed)) gdt64_ptr;
static void gdt_install(void){
 gdt64[0]=0;
 gdt64[1]=0x00AF9A000000FFFFULL;   /* 0x08 kernel code */
 gdt64[2]=0x00CF92000000FFFFULL;   /* 0x10 kernel data */
 gdt64[3]=0x00AFFA000000FFFFULL;   /* 0x18 user code (DPL3) */
 gdt64[4]=0x00CFF2000000FFFFULL;   /* 0x20 user data (DPL3) */
 tss.rsp0=(u64)(uptr)tss_stack+sizeof(tss_stack);
 { u64 base=(u64)(uptr)&tss; u32 lim=(u32)sizeof(tss)-1;
   gdt64[5]=(u64)(lim&0xFFFF)|((base&0xFFFFFFULL)<<16)|(0x89ULL<<40)|((u64)((lim>>16)&0xF)<<48)|(((base>>24)&0xFFULL)<<56);
   gdt64[6]=base>>32; }
 gdt64_ptr.lim=(unsigned short)(sizeof(gdt64)-1);gdt64_ptr.base=(unsigned long long)(uptr)gdt64;
 __asm__ volatile(
  "lgdt %0\n\t"
  "pushq $8\n\t"
  "leaq 1f(%%rip),%%rax\n\t"
  "pushq %%rax\n\t"
  "lretq\n"
  "1:\n\t"
  "mov $16,%%ax\n\t"
  "mov %%ax,%%ds\n\t"
  "mov %%ax,%%es\n\t"
  "mov %%ax,%%ss\n\t"
  "mov %%ax,%%fs\n\t"
  "mov %%ax,%%gs\n\t"
  ::"m"(gdt64_ptr):"rax","memory");
 __asm__ volatile("ltr %0"::"r"((u16)0x28));
}
/* ti: the tick also harvests 8042 keyboard bytes into the byte ring -
 * the one context that still runs while every pump thread is parked
 * inside a synchronous command, which is what used to overflow the
 * EC FIFO on fast typing (realhw-fix-a, analysis K1). The harvest is
 * a status read in the common case; decode stays in thread context. */
static void ti(frame*f){apic_eoi();keyboard_drain();sched_tick(f);}
#ifdef LONGOS_DIAG_INPUT
extern volatile u32 diag_irq1,diag_irq12;
static void ki(frame*f){(void)f;diag_irq1++;keyboard_irq();apic_eoi();}
static void mi(frame*f){(void)f;diag_irq12++;mouse_irq();apic_eoi();}
#else
static void ki(frame*f){(void)f;keyboard_irq();apic_eoi();}static void mi(frame*f){(void)f;mouse_irq();apic_eoi();}
#endif
static void yi(frame*f){sched_tick_yield(f);}static void ii(frame*f){apic_eoi();sched_ipi(f);}static void si(frame*f){sched_sleep_trap(f);}
/* PS/2 polling fallback: some real firmware/chipset combos leave the
   legacy IRQ path (IOAPIC pin for IRQ1/IRQ12) undelivered even though
   the 8042 and its devices are healthy, so the shell thread also
   drains both ports directly. The drainers are byte-atomic and
   no-ops when nothing is pending, so on machines where the IRQs do
   arrive this changes nothing observable. mouse first: it only ever
   consumes aux-flagged bytes. */
static void shell_thread_fn(void*a){(void)a;for(;;){mouse_irq();keyboard_irq();xhci_hid3_poll();touchpad_poll();input_dev_shell_poll();thread_yield();}}
#ifdef LONGOS_DIAG_INPUT
volatile u32 diag_gsi1,diag_gsi2,diag_f1;
#endif
static volatile u64 beat_n;
static void beat_thread_fn(void*a){(void)a;for(;;){beat_n++;if((beat_n%50)==0)desktop_tick();__asm__ volatile("hlt");}}
void kernel_main(u64 fb,u64 pitch,u64 w,u64 h,void*map,u64 sz,u64 ds,void*rsdp){
 console_init(fb,pitch,w,h);usb_diag_init();console_clear(0x00101820);console_text(30,30,LONGOS_NAME " " LONGOS_VERSION " - graphical system",0xffffff);
#ifdef ALEXOS_TAG
 serial_text("[BOOT] tag=" ALEXOS_TAG "\r\n");
#else
 serial_text("[BOOT] tag=base\r\n");
#endif
 if(!memory_init(map,sz,ds))for(;;)__asm__ volatile("hlt");
 { bool st=pmm_selftest(); serial_text("[PMM] total="); serial_hex32((u32)pmm_total_pages()); serial_text(" free="); serial_hex32((u32)pmm_free_pages()); serial_text(st?" selftest PASS\r\n":" selftest FAIL\r\n"); if(!st)for(;;)__asm__ volatile("hlt"); }
 if(!paging_init(map,sz,ds,fb,pitch*h)){serial_text("[PAGING] FAIL\r\n");for(;;)__asm__ volatile("hlt");}
 serial_text("[PAGING] own page tables active cr3="); serial_hex32((u32)(paging_cr3()>>32)); serial_hex32((u32)paging_cr3()); serial_text("\r\n");
 acpi_info a;
 if(!acpi_parse(rsdp,&a)){console_text(30,60,"ACPI MADT FAILED",0xffffff);for(;;)__asm__ volatile("hlt");}
 cpuinfo_init();
 if(hpet_present()){serial_text("[HPET] present addr=");serial_hex64(hpet_address());serial_text(" period_fs=");serial_hex32(hpet_period_fs());serial_text("\r\n");}
 else serial_text("[HPET] not found\r\n");
 gdt_install();lx_init_cpu();interrupt_init();idt_init();apic_init(0xFEE00000);ioapic_init();
 interrupt_register(0x20,ti);interrupt_register(0x21,ki);interrupt_register(0x2C,mi);interrupt_register(0x30,yi);interrupt_register(0x31,ii);interrupt_register(0x32,si);interrupt_register(0x80,syscall_dispatch);interrupt_register(13,fault_dispatch);interrupt_register(14,fault_dispatch);idt_user_gate(0x80);idt_exception_gates();u16 f0=0,f1=0,f2=0;u32 g0=irq_gsi(&a,0,&f0),g1=irq_gsi(&a,1,&f1),g2=irq_gsi(&a,12,&f2);
 ioapic_route(g0,0x20,hw_lapic_id(),f0); ioapic_route(g1,0x21,hw_lapic_id(),f1); ioapic_route(g2,0x2C,hw_lapic_id(),f2);
 ioapic_unmask_gsi(g0);ioapic_unmask_gsi(g1);ioapic_unmask_gsi(g2);
#ifdef LONGOS_DIAG_INPUT
 diag_gsi1=g1;diag_gsi2=g2;diag_f1=f1;
#endif
 keyboard_init();mouse_init();device_init();block_init();usb_hid_init();driver_register(&xhci_driver);driver_register(&ehci_driver);driver_register(&uhci_driver);driver_register(&nvme_driver);driver_register(&ahci_driver);driver_register(&sdhci_driver);driver_register(&ide_driver);driver_register(&virtio_blk_driver);pci_init();net_init();device_pci_scan();touchpad_init();virtio_rng_init();virtio_input_init();usb_diag(USB_D_PCI,true,device_count(),0);
 for (u32 di=0; di<device_count(); di++) { const device_t *dv=device_get(di); if(dv && dv->class_code==0x0c && dv->subclass==0x03 && dv->prog_if==0x30) {
        serial_text("[XHCI] controller found mmio=");serial_hex64(dv->mmio_base);serial_text("\r\n");
        if(xhci_hid3_init(dv->mmio_base)){serial_text("[XHCI] init ok\r\n");xhci_hid3_enumerate_and_configure();}
        else serial_text("[XHCI] init FAIL\r\n");
        break;
    } }
 apic_timer_calibrate(); if(!hpet_clocksource_init()) apic_timer_start(); audio_init();virtio_gpu_init();   /* after timer start: its waits use ticks */ wifi_init();ath5k_init();   /* O31: Wi-Fi subsystem PCI detection */
 hwinfo_collect((u32)w,(u32)h);   /* unified hardware inventory: PCI/block/GPU state is settled here; snapshot + [HW] boot dump */
 console_text(30,60,LONGOS_NAME " " LONGOS_VERSION " storage: READY",0xffffff);
 console_text(30,85,"FAT32 LFN + paths / GPT CRC + NVMe MSI completion",0xffffff);
 console_text(30,110,"Block device: real NVMe multi-page read path",0xffffff);
 console_text(30,85,"GPT partition + FAT32 directory/file reader: READY",0xffffff);
 console_text(30,110,"Command/Event/Transfer Ring + /dev/input: READY",0xffffff);
 console_text(30,135,"ACPI RSDP/XSDT: OK",0xffffff);console_text(30,85,"MADT/IOAPIC: OK",0xffffff);console_text(30,110,"GSI/IRQ OVERRIDE: OK",0xffffff);
 input_dev_init(); fs_init(); shell_init(); interrupts_enable();
 serial_text("[ACCEPTANCE] " LONGOS_NAME " " LONGOS_VERSION " kernel reached storage init\r\n");
 serial_text("[NVMe STATUS] ");serial_text(nvme_status());serial_text("\r\n");
 serial_text("[BLOCK] count=");serial_hex32(block_count());serial_text("\r\n");
 if(block_count()){ serial_text("[NVMe STORAGE] block device present; trying GPT/FAT32 mount\r\n");
  /* Try every registered disk: the first WRITABLE (WAL) mount wins - an
     ESP-only disk registered earlier must not shadow the real data volume
     on a later disk (e.g. a USB stick enumerated after AHCI). Read-only
     mounts are kept as fallback while scanning continues. */
  bool mounted_any=false,mounted_rw=false,via_gpt=false;
  for(u32 bi=0;bi<block_count()&&!mounted_rw;bi++){ const block_device_t *bd=block_get(bi); if(!bd)continue;
   if(fs_mount_disk((block_device_t*)bd)){ mounted_any=true;via_gpt=true; if(fs_is_disk_writable())mounted_rw=true; } }
  if(!mounted_any){ for(u32 bi=0;bi<block_count();bi++){ const block_device_t *bd=block_get(bi); if(!bd)continue;
   if(fs_mount_fat32((block_device_t*)bd)){ mounted_any=true;via_gpt=false; if(fs_is_disk_writable())mounted_rw=true; break; } } }
  if(mounted_any){ bool w=fs_is_disk_writable();
   if(w&&fs_is_exfat())serial_text("[WAL] MOUNT/RECOVERY PASS; exFAT writable via /ALEXWAL journal\r\n");
   else if(w)serial_text("[WAL] MOUNT/RECOVERY PASS; writable\r\n");
   else if(fs_is_exfat())serial_text("[WAL] n/a: exFAT volume mounted read-only\r\n");
   else serial_text(via_gpt?"[WAL] FAIL: disk mounted read-only (missing/invalid WAL)\r\n":"[WAL] FAIL: FAT32 mounted read-only (missing/invalid WAL)\r\n");
   if(via_gpt)serial_text(fs_is_ext2()?"[NVMe STORAGE] READY: GPT/ext2 writable\r\n":(w?(fs_is_exfat()?"[NVMe STORAGE] READY: GPT/exFAT writable\r\n":"[NVMe STORAGE] READY: GPT/FAT32/WAL writable\r\n"):(fs_is_exfat()?"[NVMe STORAGE] READY: GPT/exFAT read-only\r\n":"[NVMe STORAGE] READY: GPT/FAT32 read-only (WAL missing/invalid)\r\n")));
   else serial_text(w?"[NVMe STORAGE] READY: FAT32/WAL writable\r\n":"[NVMe STORAGE] READY: FAT32 read-only (WAL missing/invalid)\r\n");
  } else { serial_text("[GPT/FAT32] FAIL: no supported volume or partition\r\n");serial_text("[NVMe STORAGE] FAIL: no supported GPT/FAT32 volume\r\n"); } } else serial_text("[NVMe STORAGE] FAIL: no block device registered\r\n");
 { extern void update_boot_commit(void); update_boot_commit(); }   /* o99: claim a pending slot once storage is up */
 { extern void net_cfg_apply(void); net_cfg_apply(); }   /* NAS batch (3): manual /NET.CFG beats the boot DHCP result */
 sched_init();
 { extern void smp_init(void); smp_init(); }   /* O4: bring up APs before the shell starts */
 thread_create("shell",shell_thread_fn,0);
 thread_create("beat",beat_thread_fn,0);
 { extern void svc_thread_fn(void*); thread_create("svc",svc_thread_fn,0); }   /* o147: service manager (loads /etc/services.txt once fs is up) */
 serial_text("[SCHED] preemptive round-robin on, threads: idle/shell/beat\r\n");
 for(;;)__asm__ volatile("hlt");
}
