#include "virtio_blk.h"
#include "virtio.h"
#include "block.h"
#include "types.h"
#include "serial.h"

/* virtio-blk driver (O25): legacy virtio transport, one queue,
   synchronous single-flight requests like the other storage
   drivers. Capacity comes from the device config area. */

#define VBLK_T_READ  0
#define VBLK_T_WRITE 1
#define VBLK_T_FLUSH 4
#define VBLK_F_FLUSH (1u << 13)
#define VBLK_MAX_CHUNK 128          /* sectors per request (64 KiB bounce) */

typedef struct { u32 type; u32 reserved; u64 sector; } vblk_hdr_t;

typedef struct {
    u16 io;
    device_t *dev;
    vring_t q;
    u64 sectors;
    bool have_flush;
    bool ready;
} vblk_t;

static vblk_t vb;
static vblk_hdr_t vb_hdr __attribute__((aligned(16)));
static u8 vb_status __attribute__((aligned(16)));
static u8 vb_bounce[VBLK_MAX_CHUNK * 512] __attribute__((aligned(4096)));

static bool vblk_op(u32 type, u64 sector, u32 count, void *buf, bool write){
    vb_hdr.type = type; vb_hdr.reserved = 0; vb_hdr.sector = sector;
    vb_status = 0xFF;
    vring_desc_t *ds = vb.q.desc;
    ds[0].addr = (u64)(uptr)&vb_hdr; ds[0].len = 16;
    ds[0].flags = VRING_DESC_F_NEXT; ds[0].next = 1;
    u32 ndesc = 1;
    if(count){
        if(write) for(u32 i = 0; i < count * 512; i++) vb_bounce[i] = ((const u8*)buf)[i];
        ds[1].addr = (u64)(uptr)vb_bounce; ds[1].len = count * 512;
        ds[1].flags = VRING_DESC_F_NEXT | (write ? 0 : VRING_DESC_F_WRITE);
        ds[1].next = 2;
        ndesc = 2;
    }
    ds[ndesc].addr = (u64)(uptr)&vb_status; ds[ndesc].len = 1;
    ds[ndesc].flags = VRING_DESC_F_WRITE; ds[ndesc].next = 0;
    if(virtio_submit_wait(vb.io, 0, &vb.q) < 0) return false;
    if(vb_status != 0) return false;
    if(count && !write) for(u32 i = 0; i < count * 512; i++) ((u8*)buf)[i] = vb_bounce[i];
    return true;
}
static bool vblk_rw(u64 lba, u32 count, void *buf, bool write){
    if(!vb.ready || !count || lba + count > vb.sectors) return false;
    u8 *p = (u8*)buf;
    while(count){
        u32 n = count > VBLK_MAX_CHUNK ? VBLK_MAX_CHUNK : count;
        if(!vblk_op(write ? VBLK_T_WRITE : VBLK_T_READ, lba, n, p, write)) return false;
        lba += n; count -= n; p += (u64)n * 512;
    }
    return true;
}
static bool rd(block_device_t *self, u64 l, u32 n, void *b){ if(!self || !b) return false; return vblk_rw(l, n, b, false); }
static bool wr(block_device_t *self, u64 l, u32 n, const void *b){ if(!self || !b) return false; return vblk_rw(l, n, (void*)b, true); }
static bool block_flush(void *ctx){
    (void)ctx;
    if(!vb.have_flush) return true;    /* no volatile cache advertised */
    return vblk_op(VBLK_T_FLUSH, 0, 0, 0, false);
}

bool virtio_blk_probe(device_t *d){ return virtio_match(d, 0x1001); }
bool virtio_blk_start(device_t *d){
    if(!virtio_blk_probe(d)) return false;
    u16 io = virtio_io_base(d, 0x1001);
    if(!io){ serial_text("[VIRTIO-BLK INIT] FAIL no I/O BAR\r\n"); return false; }
    serial_text("[VIRTIO-BLK INIT] legacy device io=0x"); serial_hex32(io); serial_text("\r\n");
    vb.io = io; vb.dev = d; vb.ready = false;
    virtio_reset(io);
    virtio_status_set(io, VIO_ACK);
    virtio_status_set(io, VIO_DRIVER);
    u32 feats = virtio_host_features(io);
    virtio_guest_features(io, feats & VBLK_F_FLUSH);
    vb.have_flush = (feats & VBLK_F_FLUSH) != 0;
    if(!virtio_queue_init(io, 0, &vb.q)){ serial_text("[VIRTIO-BLK INIT] FAIL queue setup\r\n"); virtio_status_set(io, VIO_FAILED); return false; }
    virtio_status_set(io, VIO_DRIVER_OK);
    u8 capb[8];
    virtio_config_read(io, 0, capb, 8);
    u64 cap = 0; for(int i = 7; i >= 0; i--) cap = (cap << 8) | capb[i];
    vb.sectors = cap;
    if(!vb.sectors){ serial_text("[VIRTIO-BLK INIT] FAIL zero capacity\r\n"); return false; }
    vb.ready = true;
    block_device_t bd = { 0, 512, vb.sectors, rd, wr, &vb, block_flush };
    if(!block_register(&bd)){ serial_text("[VIRTIO-BLK INIT] FAIL block registry full\r\n"); return false; }
    serial_text("[VIRTIO-BLK INIT] PASS sectors="); serial_hex64(vb.sectors); serial_text("\r\n");
    return true;
}
void virtio_blk_stop(device_t *d){ (void)d; vb.ready = false; }
driver_t virtio_blk_driver = { "virtio-blk", virtio_blk_probe, virtio_blk_start, virtio_blk_stop };
