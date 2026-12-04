# o159 virgl probe patch (DO NOT APPLY while the o158 hanghunt is running --
# it tests the current build; apply only after the hanghunt finishes).
#
# Changes to src/virtio_gpu.c:
# 1. Declare static gpu_virgl flag (near the other statics).
# 2. Negotiate VIRTIO_GPU_F_VIRGL (bit 0) when the device offers it.
#    Current code sets driver_feature bits 0..31 = 0, so virgl commands
#    would be rejected. Read device_feature (select 0) first; if bit 0
#    is set, accept it and set gpu_virgl. On a plain virtio-gpu-pci
#    device the bit is not offered, so behaviour is unchanged there.
# 3. Add virtio_gpu_virgl_probe(): CTX_CREATE (0x0200) then CTX_DESTROY
#    (0x0201), printing [VIRGL] lines. Called once at the end of
#    virtio_gpu_init, only when gpu_virgl is set.
# Also declares the probe in src/virtio_gpu.h.
import sys

p = 'src/virtio_gpu.c'
s = open(p).read()

# --- 1. flag declaration (after gpu_ok) ---
old0 = '''static bool gpu_ok;'''
new0 = '''static bool gpu_ok;
static bool gpu_virgl; /* o159: VIRTIO_GPU_F_VIRGL negotiated */'''
assert s.count(old0) == 1, 'pattern0 count=%d' % s.count(old0)
s = s.replace(old0, new0)

# --- 2. negotiate VIRGL when offered ---
old1 = '''    mw32(cc + 0x08, 1);                          /* driver_feature_select = 1 (bits 32..63) */
    mw32(cc + 0x0C, 1);                          /* accept VERSION_1 (bit 32) */
    mw32(cc + 0x08, 0);
    mw32(cc + 0x0C, 0);'''
new1 = '''    mw32(cc + 0x08, 1);                          /* driver_feature_select = 1 (bits 32..63) */
    mw32(cc + 0x0C, 1);                          /* accept VERSION_1 (bit 32) */
    mw32(cc + 0x08, 0);
    /* o159: VIRTIO_GPU_F_VIRGL is feature bit 0. Accept it only when the
       device offers it (virtio-gpu-gl-pci does; plain virtio-gpu-pci
       does not). Without this the device rejects virgl commands. */
    { u32 devfeat0 = mr32(cc + 0x04);
      u32 drvfeat0 = (devfeat0 & 1u) ? 1u : 0u;
      mw32(cc + 0x0C, drvfeat0);
      gpu_virgl = (drvfeat0 != 0);
      if (gpu_virgl) serial_text("[VGPU] virgl feature negotiated\\r\\n"); }'''
assert s.count(old1) == 1, 'pattern1 count=%d' % s.count(old1)
s = s.replace(old1, new1)

# --- 3. probe function + call from virtio_gpu_init ---
old2 = '''bool virtio_gpu_present(void) { return gpu_ok; }'''
new2 = '''bool virtio_gpu_present(void) { return gpu_ok; }

/* o159 virgl probe: CTX_CREATE (0x0200) then CTX_DESTROY (0x0201).
   Layout (virtio-gpu spec): header 24 bytes; CTX_CREATE has ctx_id@24,
   nlen@28, debug_name@32, padding@36, name@40. Response must be
   RESP_OK_NODATA (0x1100). Prints [VIRGL] lines for the harness. */
bool virtio_gpu_virgl_probe(void) {
    if (!gpu_ok) { serial_text("[VIRGL] probe: no gpu\\r\\n"); return false; }
    hdr(cmd_buf, 0x0200);
    wr32(cmd_buf, 24, 1);            /* ctx_id = 1 */
    wr32(cmd_buf, 28, 9);            /* nlen = strlen("o159probe") */
    wr32(cmd_buf, 32, 0);            /* debug_name = 0 */
    wr32(cmd_buf, 36, 0);            /* padding */
    const char *nm = "o159probe";
    for (int i = 0; i < 9; i++) cmd_buf[40 + i] = (u8)nm[i];
    if (!gpu_cmd(24 + 24 + 9, 24)) { serial_text("[VIRGL] ctx_create: timeout\\r\\n"); return false; }
    u32 rt = rd32(resp_buf, 0);
    serial_text("[VIRGL] ctx_create resp="); serial_hex32(rt); serial_text("\\r\\n");
    if (rt != 0x1100) return false;
    hdr(cmd_buf, 0x0201);
    wr32(cmd_buf, 24, 1);            /* ctx_id = 1 */
    wr32(cmd_buf, 28, 0);            /* padding */
    if (!gpu_cmd(32, 24)) { serial_text("[VIRGL] ctx_destroy: timeout\\r\\n"); return false; }
    rt = rd32(resp_buf, 0);
    serial_text("[VIRGL] ctx_destroy resp="); serial_hex32(rt); serial_text("\\r\\n");
    return rt == 0x1100;
}'''
assert s.count(old2) == 1, 'pattern2 count=%d' % s.count(old2)
s = s.replace(old2, new2)

old3 = '''        gpu_ok = true;
        virtio_gpu_flush();'''
new3 = '''        gpu_ok = true;
        if (gpu_virgl) (void)virtio_gpu_virgl_probe();
        virtio_gpu_flush();'''
assert s.count(old3) == 1, 'pattern3 count=%d' % s.count(old3)
s = s.replace(old3, new3)

open(p, 'w').write(s)

# --- header declaration ---
h = 'src/virtio_gpu.h'
t = open(h).read()
oldh = '''bool virtio_gpu_present(void);'''
newh = '''bool virtio_gpu_present(void);
bool virtio_gpu_virgl_probe(void); /* o159 */'''
assert t.count(oldh) == 1, 'header pattern count=%d' % t.count(oldh)
t = t.replace(oldh, newh)
open(h, 'w').write(t)
print('o159 virgl probe patch applied')
