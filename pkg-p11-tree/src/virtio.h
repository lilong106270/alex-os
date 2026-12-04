#ifndef LONGOS_VIRTIO_H
#define LONGOS_VIRTIO_H
#include "device.h"
#include "pci.h"

/* Legacy (0.9) virtio PCI transport, shared by the virtio-blk and
   virtio-net drivers (O25). Polled, single-flight: callers submit a
   descriptor chain and spin for the used ring to advance. */

#define VIO_HOST_FEATURES  0x00
#define VIO_GUEST_FEATURES 0x04
#define VIO_QUEUE_PFN      0x08
#define VIO_QUEUE_SIZE     0x0C
#define VIO_QUEUE_SELECT   0x0E
#define VIO_QUEUE_NOTIFY   0x10
#define VIO_STATUS         0x12
#define VIO_ISR            0x13
#define VIO_ACK       1
#define VIO_DRIVER    2
#define VIO_DRIVER_OK 4
#define VIO_FEATURES_OK 8
#define VIO_FAILED    128
#define VRING_DESC_F_NEXT  1
#define VRING_DESC_F_WRITE 2

typedef struct { u64 addr; u32 len; u16 flags; u16 next; } vring_desc_t;
typedef struct {
    u8 *mem;
    vring_desc_t *desc;
    volatile u16 *avail_flags, *avail_idx, *avail_ring;
    volatile u16 *used_flags, *used_idx;
    volatile u32 *used_elems;      /* (id, len) pairs */
    u16 size;
    u16 avail_pos;                 /* next avail idx to publish */
    u16 used_pos;                  /* last consumed used idx */
} vring_t;

/* Find a virtio PCI device by device id and enable I/O + bus
   mastering; returns the I/O BAR base or 0. */
bool virtio_match(device_t *d, u16 device_id);
u16 virtio_io_base(device_t *d, u16 device_id);
void virtio_reset(u16 io);
u8 virtio_status(u16 io);
void virtio_status_set(u16 io, u8 bits);
u32 virtio_host_features(u16 io);
void virtio_guest_features(u16 io, u32 f);
/* Allocate and program queue `sel`; false when the queue is absent. */
bool virtio_queue_init(u16 io, u16 sel, vring_t *q);
/* Device-config reads (offset within the device-specific area). */
u32 virtio_config32(u16 io, u32 off);
void virtio_config_read(u16 io, u32 off, void *out, u32 n);
/* Publish a chain starting at desc 0 and spin until it completes.
   Returns the used length of the head descriptor, or -1 on timeout. */
long virtio_submit_wait(u16 io, u16 qsel, vring_t *q);

/* ---- Modern (1.x) virtio PCI transport, shared by later drivers
   (o137: virtio-net is the first consumer; o138 virtio-input the
   second). Common-cfg field offsets are the virtio spec values;
   the queue layout reuses the legacy vring allocation (page-aligned
   desc/avail and used segments satisfy the modern alignment rules).
   Polled only: MSI-X vectors are left unassigned (0xFFFF). */
typedef struct {
    uptr common;        /* common cfg MMIO */
    uptr notify;        /* notify cfg MMIO base */
    u32  notify_mult;
    uptr device_cfg;    /* device-specific config MMIO (0 if none) */
} virtio_modern_t;

/* Walk the PCI capability chain for virtio vendor caps (type 0x09)
   and enable Memory space + bus mastering. False when the common or
   notify cap is missing. */
bool virtio_modern_caps(const pci_device_t *dv, virtio_modern_t *m);
/* Reset the device, then set ACK | DRIVER. */
void virtio_modern_begin(virtio_modern_t *m);
/* 64-bit host features (feature_select 0 and 1 combined). */
u64 virtio_modern_host_features(virtio_modern_t *m);
void virtio_modern_guest_features(virtio_modern_t *m, u64 f);
/* Set FEATURES_OK; false when the device clears it. */
bool virtio_modern_features_ok(virtio_modern_t *m);
/* Allocate and program queue `sel`; the queue's notify offset is
   returned for virtio_modern_notify. False when the queue is absent. */
bool virtio_modern_queue_init(virtio_modern_t *m, u16 sel, vring_t *q, u16 *notify_off);
void virtio_modern_notify(virtio_modern_t *m, u16 notify_off, u16 qsel);
/* Device-config reads (offset within the device-specific area). */
void virtio_modern_config_read(virtio_modern_t *m, u32 off, void *out, u32 n);
/* Device-config writes (o138: virtio-input select/subsel queries). */
void virtio_modern_config_write(virtio_modern_t *m, u32 off, const void *in, u32 n);
/* Modern submit: like virtio_submit_wait but over the MMIO notify
   register and with no ISR ack. Returns the used length, or -1. */
long virtio_modern_submit_wait(virtio_modern_t *m, u16 notify_off, u16 qsel, vring_t *q);
void virtio_modern_driver_ok(virtio_modern_t *m);
#endif
