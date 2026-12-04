/* virtio_gpu.c - modern virtio transport + virtio-gpu 2D scanout. */
#include "virtio_gpu.h"
#include "pci.h"
#include "msi.h"
#include "interrupt.h"
#include "apic.h"
#include "memory.h"
#include "serial.h"
#include "sched.h"   /* GPU accel (B): sleeping gpu mutex needs tid + sleep */

extern void console_init(u64 base, u64 pitch, u64 w, u64 h);
extern u64 console_width(void);
extern u64 console_height(void);
extern void console_set_fb_swap(bool on);

/* ---- modern virtio PCI ---- */
typedef struct {
    uptr common;        /* common cfg MMIO */
    uptr notify;        /* notify cfg MMIO base */
    u32  notify_mult;
    uptr device_cfg;
    u16  notify_off;    /* for queue 0 */
} vmod_t;

typedef struct {
    volatile u64 addr;
    volatile u32 len;
    volatile u16 flags;
    volatile u16 next;
} vdesc_t;

#define VR_F_NEXT 1
#define VR_F_WRITE 2

static vmod_t vm;
static vdesc_t *q_desc;
static volatile u16 *q_avail_idx, *q_avail_ring, *q_used_idx;
static u16 q_size, q_avail_pos, q_used_pos;
static bool gpu_ok;
static bool gpu_virgl; /* o159: VIRTIO_GPU_F_VIRGL negotiated */
#define GPU_VECTOR 0x51
static volatile u32 gpu_irqs;
static void gpu_irq(frame *f){ (void)f; gpu_irqs++; apic_eoi(); }
u32 virtio_gpu_irq_count(void){ return gpu_irqs; }
static u8 *fb_backing;
static u32 fb_w, fb_h;
static u8 cmd_buf[4096] __attribute__((aligned(16)));
static u8 resp_buf[4096] __attribute__((aligned(16)));

static inline u8  mr8(uptr a) { return *(volatile u8 *)a; }
static inline u16 mr16(uptr a) { return *(volatile u16 *)a; }
static inline u32 mr32(uptr a) { return *(volatile u32 *)a; }
static inline u64 mr64(uptr a) { return *(volatile u64 *)a; }
static inline void mw8(uptr a, u8 v) { *(volatile u8 *)a = v; }
static inline void mw16(uptr a, u16 v) { *(volatile u16 *)a = v; }
static inline void mw32(uptr a, u32 v) { *(volatile u32 *)a = v; }
static inline void mw64(uptr a, u64 v) { *(volatile u64 *)a = v; }
static inline void fence(void) { __asm__ volatile("mfence" ::: "memory"); }

#define CC_STATUS    0x14
#define CC_Q_SELECT  0x16
#define CC_Q_SIZE    0x18
#define CC_Q_ENABLE  0x1C
#define CC_Q_NOTIFY  0x1E
#define CC_Q_DESC    0x20
#define CC_Q_DRIVER  0x28
#define CC_Q_DEVICE  0x30

static bool vmod_caps(const pci_device_t *dv) {
    u8 cap_ptr = pci_read8(dv->bus, dv->dev, dv->func, 0x34) & 0xFC;
    bool have_common = false, have_notify = false;
    while (cap_ptr) {
        u8 id = pci_read8(dv->bus, dv->dev, dv->func, cap_ptr);
        u8 next = pci_read8(dv->bus, dv->dev, dv->func, cap_ptr + 1);
        if (id == 0x09) {
            u8 cfg_type = pci_read8(dv->bus, dv->dev, dv->func, cap_ptr + 3);
            u8 bar = pci_read8(dv->bus, dv->dev, dv->func, cap_ptr + 4);
            u32 off = pci_read32(dv->bus, dv->dev, dv->func, cap_ptr + 8);
            uptr addr = 0;
            if (bar < 6 && !dv->bar_is_io[bar] && dv->bars[bar])
                addr = (uptr)(dv->bars[bar] + off);   /* pci.c stores full u64 BARs */
            if (cfg_type == 1) { vm.common = addr; have_common = true; }
            else if (cfg_type == 2) {
                vm.notify = addr;
                vm.notify_mult = pci_read32(dv->bus, dv->dev, dv->func, cap_ptr + 16);
                have_notify = true;
            }
            else if (cfg_type == 4) vm.device_cfg = addr;
        }
        cap_ptr = next;
    }
    return have_common && have_notify && vm.common && vm.notify;
}

/* NOTE: the common-cfg field offsets (from the virtio spec):
   0x00 device_feature_select, 0x04 device_feature,
   0x08 driver_feature_select, 0x0C driver_feature,
   0x10 msix_config, 0x12 num_queues, 0x14 device_status,
   0x15 config_generation, 0x16 queue_select, 0x18 queue_size,
   0x1A queue_msix_vector, 0x1C queue_enable, 0x1E queue_notify_off,
   0x20 queue_desc, 0x28 queue_avail(driver), 0x30 queue_used(device). */
static bool vmod_setup(const pci_device_t *dv) {
    if (!vmod_caps(dv)) return false;
    uptr cc = vm.common;
    mw8(cc + CC_STATUS, 0);
    u32 guard = 1000000;
    while (mr8(cc + CC_STATUS) != 0 && guard--) { }
    if (guard == 0) return false;
    mw8(cc + CC_STATUS, 1);
    mw8(cc + CC_STATUS, 1 | 2);
    mw32(cc + 0x08, 1);                          /* driver_feature_select = 1 (bits 32..63) */
    mw32(cc + 0x0C, 1);                          /* accept VERSION_1 (bit 32) */
    mw32(cc + 0x08, 0);
    /* o159: VIRTIO_GPU_F_VIRGL is feature bit 0. Accept it only when the
       device offers it (virtio-gpu-gl-pci does; plain virtio-gpu-pci
       does not). Without this the device rejects virgl commands. */
    { u32 devfeat0 = mr32(cc + 0x04);
      u32 drvfeat0 = (devfeat0 & 1u) ? 1u : 0u;
      mw32(cc + 0x0C, drvfeat0);
      gpu_virgl = (drvfeat0 != 0);
      if (gpu_virgl) serial_text("[VGPU] virgl feature negotiated\r\n"); }
    mw8(cc + CC_STATUS, 1 | 2 | 8);              /* FEATURES_OK */
    if (!(mr8(cc + CC_STATUS) & 8)) { serial_text("[VGPU] diag: FEATURES_OK rejected\r\n"); return false; }
    /* queue 0 (controlq). o159: virtio-gpu-gl-pci reports q_size=256;
       the old hard cap of 128 rejected it outright. Queue memory is now
       sized from the actual q_size (desc 16B + avail 2B + used 8B per
       entry): 256 entries need ~6.7 KiB, so 2 frames still suffice, but
       the allocation scales instead of assuming a size. */
    mw16(cc + CC_Q_SELECT, 0);
    q_size = mr16(cc + CC_Q_SIZE);
    if (!q_size || q_size > 4096) { serial_text("[VGPU] diag: bad q_size="); serial_hex32(q_size); serial_text("\r\n"); return false; }
    vm.notify_off = mr16(cc + CC_Q_NOTIFY);
    u32 q_bytes = 16 * q_size + 4 + 2 * q_size + 4 + 8 * q_size + 16;
    u32 q_frames = (q_bytes + 4095) / 4096;
    u64 qp = pmm_alloc_frames(q_frames);
    if (!qp) { serial_text("[VGPU] diag: no queue frames\r\n"); return false; }
    u8 *q = (u8 *)(uptr)qp;
    for (u32 i = 0; i < q_frames * 4096; i++) q[i] = 0;
    q_desc = (vdesc_t *)q;
    u8 *avail = q + 16 * q_size;
    q_avail_idx = (volatile u16 *)(avail + 2);
    q_avail_ring = (volatile u16 *)(avail + 4);
    u8 *used = q + ((16 * q_size + 4 + 2 * q_size + 2 + 3) & ~3u);
    q_used_idx = (volatile u16 *)(used + 2);
    mw64(cc + CC_Q_DESC, qp);
    mw64(cc + CC_Q_DRIVER, (u64)(uptr)avail);
    mw64(cc + CC_Q_DEVICE, (u64)(uptr)used);
    mw16(cc + CC_Q_ENABLE, 1);
    /* O36-5: MSI-X for the control queue (entry 0 -> GPU_VECTOR).
       Commands still poll the used ring; the interrupt is a live
       completion signal, counted for irqstat. */
    mw16(cc + 0x1A, 0xFFFF);
    if (pci_msix_enable((pci_device_t *)dv, GPU_VECTOR, 0) == 0) {
        interrupt_register(GPU_VECTOR, gpu_irq);
        mw16(cc + 0x1A, 0);
    }
    mw8(cc + CC_STATUS, 1 | 2 | 8 | 4);          /* DRIVER_OK */
    (void)dv;
    return true;
}

/* GPU accel (B): the present thread flushes alongside the beat
   thread, so gpu_cmd needs a mutex. Sleeping, sbx_send_lock-shaped
   (gate + owner tid + depth, 1-tick backoff): the submit+poll is one
   outstanding command over the shared cmd/resp buffers and the single
   virtqueue, and the 50M poll guard must not run IRQ-off. Leaf lock:
   no caller holds another lock across gpu_cmd. */
static volatile int gpu_send_gate;
static volatile int gpu_send_owner = -1;
static volatile int gpu_send_depth;
static void gpu_lock(void) {
    int me = sched_current_tid();
    for (;;) {
        while (__sync_lock_test_and_set(&gpu_send_gate, 1)) { }
        if (gpu_send_owner == me) { gpu_send_depth++; __sync_lock_release(&gpu_send_gate); return; }
        if (gpu_send_owner == -1) { gpu_send_owner = me; gpu_send_depth = 1; __sync_lock_release(&gpu_send_gate); return; }
        __sync_lock_release(&gpu_send_gate);
        thread_sleep_ticks(1);
    }
}
static void gpu_unlock(void) {
    while (__sync_lock_test_and_set(&gpu_send_gate, 1)) { }
    if (gpu_send_owner == sched_current_tid() && --gpu_send_depth <= 0) { gpu_send_depth = 0; gpu_send_owner = -1; }
    __sync_lock_release(&gpu_send_gate);
}

/* Submit one command (cmd_buf) with a response buffer (resp_buf). */
static bool gpu_cmd(u32 cmd_len, u32 resp_len) {
    bool ok = false;
    gpu_lock();
    q_desc[0].addr = (u64)(uptr)cmd_buf; q_desc[0].len = cmd_len;
    q_desc[0].flags = VR_F_NEXT; q_desc[0].next = 1;
    q_desc[1].addr = (u64)(uptr)resp_buf; q_desc[1].len = resp_len;
    q_desc[1].flags = VR_F_WRITE; q_desc[1].next = 0;
    fence();
    q_avail_ring[q_avail_pos % q_size] = 0;
    fence();
    q_avail_pos++;
    *q_avail_idx = q_avail_pos;
    fence();
    mw16(vm.notify + (uptr)vm.notify_off * vm.notify_mult, 0);
    u32 guard = 50000000;
    while (guard--) {
        if (*q_used_idx != q_used_pos) { q_used_pos++; ok = true; break; }
    }
    if (!ok) serial_text("[VGPU] command timeout\r\n");
    gpu_unlock();
    return ok;
}

static void hdr(u8 *p, u32 type) {
    for (int i = 0; i < 24; i++) p[i] = 0;
    *(volatile u32 *)(p + 0) = type;
}
static void wr32(u8 *p, u32 off, u32 v) { *(volatile u32 *)(p + off) = v; }
static u32 rd32(const u8 *p, u32 off) { return *(const volatile u32 *)(p + off); }

bool virtio_gpu_present(void) { return gpu_ok; }
bool virtio_gpu_virgl(void) { return gpu_virgl; }

/* o159 virgl probe: CTX_CREATE (0x0200) then CTX_DESTROY (0x0201).
   Layout per /usr/include/linux/virtio_gpu.h: hdr 24 B with ctx_id@16;
   CTX_CREATE body nlen@24, context_init@28 (=1, VIRTIO_GPU_CAPSET_VIRGL),
   debug_name[64]@32; total 96 B. CTX_DESTROY is the 24 B header alone.
   Response must be RESP_OK_NODATA (0x1100). Prints [VIRGL] lines. */
bool virtio_gpu_virgl_probe(void) {
    if (!gpu_ok) { serial_text("[VIRGL] probe: no gpu\r\n"); return false; }
    hdr(cmd_buf, 0x0200);
    wr32(cmd_buf, 16, 1);            /* hdr.ctx_id = 1 */
    wr32(cmd_buf, 24, 9);            /* nlen = strlen("o159probe") */
    wr32(cmd_buf, 28, 1);            /* context_init = VIRTIO_GPU_CAPSET_VIRGL */
    for (int i = 0; i < 64; i++) cmd_buf[32 + i] = 0;
    const char *nm = "o159probe";
    for (int i = 0; i < 9; i++) cmd_buf[32 + i] = (u8)nm[i];
    if (!gpu_cmd(96, 24)) { serial_text("[VIRGL] ctx_create: timeout\r\n"); return false; }
    u32 rt = rd32(resp_buf, 0);
    serial_text("[VIRGL] ctx_create resp="); serial_hex32(rt); serial_text("\r\n");
    if (rt != 0x1100) return false;
    hdr(cmd_buf, 0x0201);
    wr32(cmd_buf, 16, 1);            /* hdr.ctx_id = 1 */
    if (!gpu_cmd(24, 24)) { serial_text("[VIRGL] ctx_destroy: timeout\r\n"); return false; }
    rt = rd32(resp_buf, 0);
    serial_text("[VIRGL] ctx_destroy resp="); serial_hex32(rt); serial_text("\r\n");
    return rt == 0x1100;
}

bool virtio_gpu_init(void) {
    for (u32 i = 0; i < pci_count(); i++) {
        const pci_device_t *dv = pci_device(i);
        if (!dv || dv->vendor != 0x1AF4 || dv->device != 0x1050) continue;
        u16 cmdw = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04, (u16)(cmdw | 0x0002 | 0x0004));
        if (!vmod_setup(dv)) { serial_text("[VGPU] transport setup failed\r\n"); return false; }
        u32 nscan = vm.device_cfg ? mr32(vm.device_cfg + 8) : 1;
        /* GET_DISPLAY_INFO */
        hdr(cmd_buf, 0x0100);
        if (!gpu_cmd(24, 24 + 16 * 24)) return false;
        u32 resp_type = rd32(resp_buf, 0);
        if (resp_type != 0x1101) {   /* RESP_OK_DISPLAY_INFO = 0x1101 */
            serial_text("[VGPU] display-info refused type="); serial_hex32(resp_type);
            serial_text("\r\n"); return false;
        }
        u32 dw = (u32)console_width(), dh = (u32)console_height();
        fb_w = dw; fb_h = dh;
        u64 bytes = (u64)fb_w * fb_h * 4;
        u64 frames = (bytes + 4095) / 4096;
        u64 fbp = pmm_alloc_frames((u32)frames);
        if (!fbp) { serial_text("[VGPU] no framebuffer memory\r\n"); return false; }
        fb_backing = (u8 *)(uptr)fbp;
        /* start cleared to the desktop background; the desktop's
           next render repaints everything into the backing buffer */
        for (u64 k = 0; k < bytes / 4; k++) ((volatile u32 *)fb_backing)[k] = 0x00101820u;
        /* CREATE_2D: resource 1, format B8G8R8A8_UNORM(1) */
        hdr(cmd_buf, 0x0101);
        wr32(cmd_buf, 24, 1); wr32(cmd_buf, 28, 1); wr32(cmd_buf, 32, fb_w); wr32(cmd_buf, 36, fb_h);
        if (!gpu_cmd(40, 24) || rd32(resp_buf, 0) != 0x1100) { serial_text("[VGPU] create2d failed\r\n"); return false; }
        /* ATTACH_BACKING: one entry covering the whole framebuffer */
        hdr(cmd_buf, 0x0106);
        wr32(cmd_buf, 24, 1); wr32(cmd_buf, 28, 1);
        *(volatile u64 *)(cmd_buf + 32) = fbp;
        wr32(cmd_buf, 40, (u32)bytes); wr32(cmd_buf, 44, 0);
        if (!gpu_cmd(48, 24) || rd32(resp_buf, 0) != 0x1100) { serial_text("[VGPU] attach failed\r\n"); return false; }
        /* SET_SCANOUT 0 */
        hdr(cmd_buf, 0x0103);
        wr32(cmd_buf, 24, 0); wr32(cmd_buf, 28, 0); wr32(cmd_buf, 32, fb_w); wr32(cmd_buf, 36, fb_h);
        wr32(cmd_buf, 40, 0); wr32(cmd_buf, 44, 1);
        if (!gpu_cmd(48, 24) || rd32(resp_buf, 0) != 0x1100) { serial_text("[VGPU] scanout failed\r\n"); return false; }
        /* repoint the renderer at the backing buffer (BGRX, no swap) */
        console_set_fb_swap(false);
        console_init(fbp, (u64)fb_w * 4, fb_w, fb_h);
        gpu_ok = true;
        if (gpu_virgl) (void)virtio_gpu_virgl_probe();
        virtio_gpu_flush();
        serial_text("[VGPU] virtio-gpu scanout active res="); serial_hex32(fb_w);
        serial_text("x"); serial_hex32(fb_h);
        serial_text(" scanouts="); serial_hex32(nscan); serial_text("\r\n");
        return true;
    }
    return false;
}

/* o148: damage-region flush. The console layer tracks the bounding
   box of every write since the last flush; an idle beat transfers
   nothing at all. TRANSFER_TO_HOST_2D + RESOURCE_FLUSH take the
   same rect (resource 1, offset 0). Counters are serial-visible
   for the o148 probe: xfer_bytes (cumulative) and skip_n. */
extern u32 console_take_dirty(u64 *xs, u64 *ys, u64 *ws, u64 *hs, u32 max);
static u64 xfer_bytes; static u64 skip_n;
/* Field layout evidence (o36/o41 + every demo since): the 2D
   commands put the rect FIRST after the 24-byte header -
   SET_SCANOUT wrote r=(0,0,fb_w,fb_h),scanout=0,res=1 and
   RESOURCE_FLUSH wrote r=(0,0,fb_w,fb_h),res=1, so:
   TRANSFER_TO_HOST_2D: r@24, offset(u64)@40, resource_id@48;
   RESOURCE_FLUSH: r@24, resource_id@40, padding@44.
   Do NOT "fix" these to resource-first; that layout shows a
   black screen (o36's 0x02xx lesson, same family). */
static void flush_rect(u64 x, u64 y, u64 w, u64 h) {
    hdr(cmd_buf, 0x0105);
    wr32(cmd_buf, 24, (u32)x); wr32(cmd_buf, 28, (u32)y);
    wr32(cmd_buf, 32, (u32)w); wr32(cmd_buf, 36, (u32)h);
    *(volatile u64 *)(cmd_buf + 40) = 0;
    wr32(cmd_buf, 48, 1); wr32(cmd_buf, 52, 0);
    if (!gpu_cmd(56, 24)) return;
    hdr(cmd_buf, 0x0104);
    wr32(cmd_buf, 24, (u32)x); wr32(cmd_buf, 28, (u32)y);
    wr32(cmd_buf, 32, (u32)w); wr32(cmd_buf, 36, (u32)h);
    wr32(cmd_buf, 40, 1); wr32(cmd_buf, 44, 0);
    (void)gpu_cmd(48, 24);
    xfer_bytes += w * h * 4;
}
void virtio_gpu_flush(void) {
    if (!gpu_ok) return;
    u64 xs[16], ys[16], ws[16], hs[16];
    u32 n = console_take_dirty(xs, ys, ws, hs, 16);
    if (!n) { skip_n++; return; }
    /* GPU accel (B): the present thread flushes per PRESENT, so the
       per-rect dmg lines would flood the log; print them every 30th
       flush (same cadence as the PRESENT log). The summary line below
       stays on every flush: the bench driver pairs on it. */
    static u32 flush_log_n;
    bool log_dmg = (++flush_log_n == 1 || (flush_log_n % 30) == 0);
    u64 tot = 0;
    for (u32 i = 0; i < n; i++) {
        u64 x = xs[i], y = ys[i], w = ws[i], h = hs[i];
        if (x + w > fb_w) w = fb_w - x;
        if (y + h > fb_h) h = fb_h - y;
        if (!w || !h) continue;
        flush_rect(x, y, w, h);
        tot += w * h * 4;
        if (log_dmg) {
            serial_text("[VGPU] dmg x="); serial_hex32((u32)x); serial_text(" y="); serial_hex32((u32)y);
            serial_text(" w="); serial_hex32((u32)w); serial_text(" h="); serial_hex32((u32)h);
            serial_text("\r\n");
        }
    }
    serial_text("[VGPU] flush n="); serial_hex32(n); serial_text(" bytes="); serial_hex64(tot);
    serial_text(" tot="); serial_hex64(xfer_bytes); serial_text(" skip="); serial_hex64(skip_n);
    serial_text("\r\n");
}
