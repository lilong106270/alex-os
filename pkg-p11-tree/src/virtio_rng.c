/* virtio_rng.c - legacy virtio entropy source (O36).
   Queue 0 is the receive queue: the device WRITES random bytes into
   the posted buffer. Single-flight polled submits, same transport as
   virtio-blk/net. */
#include "virtio_rng.h"
#include "virtio.h"
#include "pci.h"
#include "serial.h"

static u16 vr_io;
static vring_t vr_q;
static bool vr_ok;
static u8 vr_buf[512];

bool virtio_rng_present(void) { return vr_ok; }

bool virtio_rng_init(void) {
    for (u32 i = 0; i < pci_count(); i++) {
        const pci_device_t *dv = pci_device(i);
        if (!dv || dv->vendor != 0x1AF4 || dv->device != 0x1005) continue;
        device_t shim;
        for (u32 k = 0; k < sizeof(shim); k++) ((u8 *)&shim)[k] = 0;
        shim.bus = DEV_BUS_PCI; shim.pci_bus = dv->bus; shim.pci_dev = dv->dev; shim.pci_func = dv->func;
        shim.vendor_id = dv->vendor; shim.device_id = dv->device;
        u16 io = virtio_io_base(&shim, 0x1005);
        if (!io) continue;
        vr_io = io;
        virtio_reset(io);
        virtio_status_set(io, VIO_ACK);
        virtio_status_set(io, VIO_DRIVER);
        virtio_guest_features(io, 0);
        if (!virtio_queue_init(io, 0, &vr_q)) { vr_io = 0; continue; }
        virtio_status_set(io, VIO_DRIVER_OK);
        vr_ok = true;
        serial_text("[VRNG] virtio-rng ready\r\n");
        return true;
    }
    return false;
}

int virtio_rng_read(u8 *out, u32 n) {
    if (!vr_ok) return 0;
    u32 done = 0;
    while (done < n) {
        u32 want = n - done;
        if (want > sizeof(vr_buf)) want = sizeof(vr_buf);
        vr_q.desc[0].addr = (u64)(uptr)vr_buf;
        vr_q.desc[0].len = want;
        vr_q.desc[0].flags = VRING_DESC_F_WRITE;
        vr_q.desc[0].next = 0;
        long used = virtio_submit_wait(vr_io, 0, &vr_q);
        if (used <= 0) break;
        if ((u32)used > want) used = (long)want;
        for (long k = 0; k < used; k++) out[done + (u32)k] = vr_buf[k];
        done += (u32)used;
    }
    return (int)done;
}
