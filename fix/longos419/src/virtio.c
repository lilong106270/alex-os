#include "virtio.h"
#include "pci.h"
#include "memory.h"
#include "serial.h"

static inline void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static inline u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static inline u16 inw(u16 p){ u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u32 inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void spin(u32 n){ for(u32 i = 0; i < n; i++) __asm__ volatile("pause"); }
static void fence(void){ __asm__ volatile("mfence" ::: "memory"); }

static inline void pci_outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static u32 pci_cfg_rd(u8 b, u8 d, u8 f, u8 o){ u32 a = 0x80000000u | ((u32)b << 16) | ((u32)d << 11) | ((u32)f << 8) | (o & 0xfcu); pci_outl(0xcf8, a); u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"((u16)0xcfc)); return v; }
static void pci_cfg_wr(u8 b, u8 d, u8 f, u8 o, u32 v){ u32 a = 0x80000000u | ((u32)b << 16) | ((u32)d << 11) | ((u32)f << 8) | (o & 0xfcu); pci_outl(0xcf8, a); pci_outl(0xcfc, v); }

bool virtio_match(device_t *d, u16 device_id){
    return d && d->bus == DEV_BUS_PCI && d->vendor_id == 0x1AF4 && d->device_id == device_id;
}

u16 virtio_io_base(device_t *d, u16 device_id){
    if(!virtio_match(d, device_id)) return 0;
    u32 bar0 = pci_cfg_rd(d->pci_bus, d->pci_dev, d->pci_func, 0x10);
    if(!(bar0 & 1)) return 0;                       /* legacy transport needs the I/O BAR */
    u32 cmd = pci_cfg_rd(d->pci_bus, d->pci_dev, d->pci_func, 4);
    pci_cfg_wr(d->pci_bus, d->pci_dev, d->pci_func, 4, cmd | 0x00000005u);  /* I/O + bus master */
    return (u16)(bar0 & ~3u);
}

u8 virtio_status(u16 io){ return inb(io + VIO_STATUS); }
void virtio_status_set(u16 io, u8 bits){ outb(io + VIO_STATUS, (u8)(inb(io + VIO_STATUS) | bits)); }
void virtio_reset(u16 io){
    outb(io + VIO_STATUS, 0);
    for(u32 t = 0; t < 1000000 && inb(io + VIO_STATUS) != 0; t++) spin(1);
}
u32 virtio_host_features(u16 io){ return inl(io + VIO_HOST_FEATURES); }
void virtio_guest_features(u16 io, u32 f){ outl(io + VIO_GUEST_FEATURES, f); }

/* vring layout (legacy): descriptor table, then the avail ring,
   page aligned, then the used ring. */
static u32 align_up(u32 v, u32 a){ return (v + a - 1) & ~(a - 1); }

/* Shared vring allocation (legacy and modern): descriptor table,
   then the avail ring, page aligned, then the used ring. The
   page-aligned segments also satisfy the modern alignment rules
   (avail 2-byte, used 4-byte aligned). Returns the physical base
   of the allocation, or 0. */
static u64 virtio_vring_alloc(vring_t *q, u16 size){
    u32 avail_bytes = 16u * size + 4u + 2u * size + 2u;
    u32 used_bytes = 4u + 8u * size + 2u;
    u32 total = align_up(avail_bytes, 4096) + align_up(used_bytes, 4096);
    u32 frames = total / 4096;
    u64 phys = pmm_alloc_frames(frames);
    if(!phys) return 0;
    u8 *mem = (u8*)(uptr)phys;
    for(u32 i = 0; i < total; i++) mem[i] = 0;
    q->mem = mem;
    q->desc = (vring_desc_t*)mem;
    u8 *av = mem + 16u * size;
    q->avail_flags = (volatile u16*)(av + 0);
    q->avail_idx = (volatile u16*)(av + 2);
    q->avail_ring = (volatile u16*)(av + 4);
    u8 *us = mem + align_up(avail_bytes, 4096);
    q->used_flags = (volatile u16*)(us + 0);
    q->used_idx = (volatile u16*)(us + 2);
    q->used_elems = (volatile u32*)(us + 4);
    q->size = size;
    q->avail_pos = 0;
    q->used_pos = 0;
    return phys;
}

bool virtio_queue_init(u16 io, u16 sel, vring_t *q){
    outw(io + VIO_QUEUE_SELECT, sel);
    u16 size = inw(io + VIO_QUEUE_SIZE);
    if(!size) return false;
    u64 phys = virtio_vring_alloc(q, size);
    if(!phys) return false;
    outl(io + VIO_QUEUE_PFN, (u32)(phys >> 12));
    return true;
}

/* The device-specific config area starts at 0x14 in the legacy I/O
   space. (The 0x18 variant applies only once a driver enables
   MSI-X, which the polled drivers never do.) */
void virtio_config_read(u16 io, u32 off, void *out, u32 n){
    u32 base = (u32)io + 0x14 + off;
    u8 *o = (u8*)out;
    for(u32 i = 0; i < n; i++) o[i] = inb((u16)(base + i));
}
u32 virtio_config32(u16 io, u32 off){
    return inl((u16)((u32)io + 0x14 + off));
}

long virtio_submit_wait(u16 io, u16 qsel, vring_t *q){
    q->avail_ring[q->avail_pos % q->size] = 0;      /* head descriptor index */
    fence();
    q->avail_pos++;
    *q->avail_idx = q->avail_pos;
    fence();
    outw(io + VIO_QUEUE_NOTIFY, qsel);
    for(u32 t = 0; t < 20000000; t++){
        if(*q->used_idx != q->used_pos){
            fence();
            u32 id = q->used_elems[2 * (q->used_pos % q->size)];
            u32 len = q->used_elems[2 * (q->used_pos % q->size) + 1];
            q->used_pos++;
            (void)inb(io + VIO_ISR);                /* ack */
            if(id != 0) return -1;
            return (long)len;
        }
        spin(1);
    }
    serial_text("[VIRTIO] submit timeout\r\n");
    return -1;
}

/* ---- Modern (1.x) virtio PCI transport ---- */

static inline u8  vmr8(uptr a) { return *(volatile u8 *)a; }
static inline u16 vmr16(uptr a) { return *(volatile u16 *)a; }
static inline u32 vmr32(uptr a) { return *(volatile u32 *)a; }
static inline void vmw8(uptr a, u8 v) { *(volatile u8 *)a = v; }
static inline void vmw16(uptr a, u16 v) { *(volatile u16 *)a = v; }
static inline void vmw32(uptr a, u32 v) { *(volatile u32 *)a = v; }
static inline void vmw64(uptr a, u64 v) { *(volatile u64 *)a = v; }

/* Common-cfg field offsets (virtio spec 1.x):
   0x00 feature_select(dev), 0x04 feature(dev), 0x08 feature_select(drv),
   0x0C feature(drv), 0x10 msix_config, 0x12 num_queues, 0x14 status,
   0x15 config_generation, 0x16 queue_select, 0x18 queue_size,
   0x1A queue_msix_vector, 0x1C queue_enable, 0x1E queue_notify_off,
   0x20 queue_desc, 0x28 queue_avail, 0x30 queue_used. */
#define VM_CC_DEV_FEAT_SEL  0x00
#define VM_CC_DEV_FEAT      0x04
#define VM_CC_DRV_FEAT_SEL  0x08
#define VM_CC_DRV_FEAT      0x0C
#define VM_CC_STATUS        0x14
#define VM_CC_Q_SELECT      0x16
#define VM_CC_Q_SIZE        0x18
#define VM_CC_Q_MSIX        0x1A
#define VM_CC_Q_ENABLE      0x1C
#define VM_CC_Q_NOTIFY_OFF  0x1E
#define VM_CC_Q_DESC        0x20
#define VM_CC_Q_DRIVER      0x28
#define VM_CC_Q_DEVICE      0x30

bool virtio_modern_caps(const pci_device_t *dv, virtio_modern_t *m){
    m->common = 0; m->notify = 0; m->notify_mult = 0; m->device_cfg = 0;
    u8 cap_ptr = pci_read8(dv->bus, dv->dev, dv->func, 0x34) & 0xFC;
    bool have_common = false, have_notify = false;
    while(cap_ptr){
        u8 id = pci_read8(dv->bus, dv->dev, dv->func, cap_ptr);
        u8 next = pci_read8(dv->bus, dv->dev, dv->func, cap_ptr + 1);
        if(id == 0x09){
            u8 cfg_type = pci_read8(dv->bus, dv->dev, dv->func, cap_ptr + 3);
            u8 bar = pci_read8(dv->bus, dv->dev, dv->func, cap_ptr + 4);
            u32 off = pci_read32(dv->bus, dv->dev, dv->func, cap_ptr + 8);
            uptr addr = 0;
            if(bar < 6 && !dv->bar_is_io[bar] && dv->bars[bar])
                addr = (uptr)(dv->bars[bar] + off);
            if(cfg_type == 1){ m->common = addr; have_common = true; }
            else if(cfg_type == 2){
                m->notify = addr;
                m->notify_mult = pci_read32(dv->bus, dv->dev, dv->func, cap_ptr + 16);
                have_notify = true;
            }
            else if(cfg_type == 4) m->device_cfg = addr;
        }
        cap_ptr = next;
    }
    if(!have_common || !have_notify || !m->common || !m->notify) return false;
    /* MMIO transport needs Memory space + bus mastering. */
    u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
    pci_write16(dv->bus, dv->dev, dv->func, 0x04, (u16)(cmd | 0x0006u));
    return true;
}

void virtio_modern_begin(virtio_modern_t *m){
    vmw8(m->common + VM_CC_STATUS, 0);
    for(u32 t = 0; t < 1000000 && vmr8(m->common + VM_CC_STATUS) != 0; t++) spin(1);
    vmw8(m->common + VM_CC_STATUS, VIO_ACK);
    vmw8(m->common + VM_CC_STATUS, (u8)(VIO_ACK | VIO_DRIVER));
}

u64 virtio_modern_host_features(virtio_modern_t *m){
    vmw32(m->common + VM_CC_DEV_FEAT_SEL, 0);
    u32 lo = vmr32(m->common + VM_CC_DEV_FEAT);
    vmw32(m->common + VM_CC_DEV_FEAT_SEL, 1);
    u32 hi = vmr32(m->common + VM_CC_DEV_FEAT);
    return (u64)lo | ((u64)hi << 32);
}

void virtio_modern_guest_features(virtio_modern_t *m, u64 f){
    vmw32(m->common + VM_CC_DRV_FEAT_SEL, 0);
    vmw32(m->common + VM_CC_DRV_FEAT, (u32)f);
    vmw32(m->common + VM_CC_DRV_FEAT_SEL, 1);
    vmw32(m->common + VM_CC_DRV_FEAT, (u32)(f >> 32));
}

bool virtio_modern_features_ok(virtio_modern_t *m){
    vmw8(m->common + VM_CC_STATUS, (u8)(VIO_ACK | VIO_DRIVER | VIO_FEATURES_OK));
    return (vmr8(m->common + VM_CC_STATUS) & VIO_FEATURES_OK) != 0;
}

bool virtio_modern_queue_init(virtio_modern_t *m, u16 sel, vring_t *q, u16 *notify_off){
    vmw16(m->common + VM_CC_Q_SELECT, sel);
    u16 size = vmr16(m->common + VM_CC_Q_SIZE);
    if(!size) return false;
    u64 phys = virtio_vring_alloc(q, size);
    if(!phys) return false;
    *notify_off = vmr16(m->common + VM_CC_Q_NOTIFY_OFF);
    u32 avail_bytes = 16u * size + 4u + 2u * size + 2u;
    vmw64(m->common + VM_CC_Q_DESC, phys);
    vmw64(m->common + VM_CC_Q_DRIVER, phys + 16u * size);
    vmw64(m->common + VM_CC_Q_DEVICE, phys + align_up(avail_bytes, 4096));
    vmw16(m->common + VM_CC_Q_MSIX, 0xFFFF);   /* polled: no MSI-X vector */
    vmw16(m->common + VM_CC_Q_ENABLE, 1);
    return true;
}

void virtio_modern_notify(virtio_modern_t *m, u16 notify_off, u16 qsel){
    vmw16(m->notify + (uptr)notify_off * m->notify_mult, qsel);
}

void virtio_modern_config_read(virtio_modern_t *m, u32 off, void *out, u32 n){
    u8 *o = (u8*)out;
    if(!m->device_cfg){ for(u32 i = 0; i < n; i++) o[i] = 0; return; }
    for(u32 i = 0; i < n; i++) o[i] = vmr8(m->device_cfg + off + i);
}

/* o138: device-config byte writes (virtio-input's select/subsel query
   protocol needs them; reads alone cannot select what to query). */
void virtio_modern_config_write(virtio_modern_t *m, u32 off, const void *in, u32 n){
    const u8 *p = (const u8*)in;
    if(!m->device_cfg) return;
    for(u32 i = 0; i < n; i++) vmw8(m->device_cfg + off + i, p[i]);
}

long virtio_modern_submit_wait(virtio_modern_t *m, u16 notify_off, u16 qsel, vring_t *q){
    q->avail_ring[q->avail_pos % q->size] = 0;      /* head descriptor index */
    fence();
    q->avail_pos++;
    *q->avail_idx = q->avail_pos;
    fence();
    virtio_modern_notify(m, notify_off, qsel);
    for(u32 t = 0; t < 20000000; t++){
        if(*q->used_idx != q->used_pos){
            fence();
            u32 id = q->used_elems[2 * (q->used_pos % q->size)];
            u32 len = q->used_elems[2 * (q->used_pos % q->size) + 1];
            q->used_pos++;
            if(id != 0) return -1;
            return (long)len;
        }
        spin(1);
    }
    serial_text("[VIRTIO] modern submit timeout\r\n");
    return -1;
}

void virtio_modern_driver_ok(virtio_modern_t *m){
    vmw8(m->common + VM_CC_STATUS, (u8)(VIO_ACK | VIO_DRIVER | VIO_FEATURES_OK | VIO_DRIVER_OK));
}
