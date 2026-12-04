#!/usr/bin/env python3
"""o159 fix: correct the virgl probe command layout.

The first probe (patch_o159_virgl.py) put ctx_id in the command BODY
and shifted every field by 4. The authoritative layout is
/usr/include/linux/virtio_gpu.h:

  struct virtio_gpu_ctrl_hdr { type@0, flags@4, fence_id@8,
                               ctx_id@16, ring_idx@20, padding[3]@21 }; // 24 B
  struct virtio_gpu_ctx_create { hdr; nlen@24; context_init@28;
                                 char debug_name[64]@32 };              // 96 B total
  struct virtio_gpu_ctx_destroy { hdr; };                               // 24 B total

context_init low byte = capset id, VIRTIO_GPU_CAPSET_VIRGL = 1.
So: ctx_id goes in the HEADER @16, nlen=9, context_init=1,
debug_name "o159probe" @32 zero-padded, cmd length 96.
CTX_DESTROY is just the 24-byte header with ctx_id=1 @16.
"""
import sys

P = "src/virtio_gpu.c"
s = open(P).read()

OLD_COMMENT = """/* o159 virgl probe: CTX_CREATE (0x0200) then CTX_DESTROY (0x0201).
   Layout (virtio-gpu spec): header 24 bytes; CTX_CREATE has ctx_id@24,
   nlen@28, debug_name@32, padding@36, name@40. Response must be
   RESP_OK_NODATA (0x1100). Prints [VIRGL] lines for the harness. */"""
NEW_COMMENT = """/* o159 virgl probe: CTX_CREATE (0x0200) then CTX_DESTROY (0x0201).
   Layout per /usr/include/linux/virtio_gpu.h: hdr 24 B with ctx_id@16;
   CTX_CREATE body nlen@24, context_init@28 (=1, VIRTIO_GPU_CAPSET_VIRGL),
   debug_name[64]@32; total 96 B. CTX_DESTROY is the 24 B header alone.
   Response must be RESP_OK_NODATA (0x1100). Prints [VIRGL] lines. */"""
assert OLD_COMMENT in s, "probe comment anchor not found"
s = s.replace(OLD_COMMENT, NEW_COMMENT)

OLD_BODY = """    hdr(cmd_buf, 0x0200);
    wr32(cmd_buf, 24, 1);            /* ctx_id = 1 */
    wr32(cmd_buf, 28, 9);            /* nlen = strlen("o159probe") */
    wr32(cmd_buf, 32, 0);            /* debug_name = 0 */
    wr32(cmd_buf, 36, 0);            /* padding */
    const char *nm = "o159probe";
    for (int i = 0; i < 9; i++) cmd_buf[40 + i] = (u8)nm[i];
    if (!gpu_cmd(24 + 24 + 9, 24)) { serial_text("[VIRGL] ctx_create: timeout\\r\\n"); return false; }"""
NEW_BODY = """    hdr(cmd_buf, 0x0200);
    wr32(cmd_buf, 16, 1);            /* hdr.ctx_id = 1 */
    wr32(cmd_buf, 24, 9);            /* nlen = strlen("o159probe") */
    wr32(cmd_buf, 28, 1);            /* context_init = VIRTIO_GPU_CAPSET_VIRGL */
    for (int i = 0; i < 64; i++) cmd_buf[32 + i] = 0;
    const char *nm = "o159probe";
    for (int i = 0; i < 9; i++) cmd_buf[32 + i] = (u8)nm[i];
    if (!gpu_cmd(96, 24)) { serial_text("[VIRGL] ctx_create: timeout\\r\\n"); return false; }"""
assert OLD_BODY in s, "ctx_create body anchor not found"
s = s.replace(OLD_BODY, NEW_BODY)

OLD_DESTROY = """    hdr(cmd_buf, 0x0201);
    wr32(cmd_buf, 24, 1);            /* ctx_id = 1 */
    wr32(cmd_buf, 28, 0);            /* padding */
    if (!gpu_cmd(32, 24)) { serial_text("[VIRGL] ctx_destroy: timeout\\r\\n"); return false; }"""
NEW_DESTROY = """    hdr(cmd_buf, 0x0201);
    wr32(cmd_buf, 16, 1);            /* hdr.ctx_id = 1 */
    if (!gpu_cmd(24, 24)) { serial_text("[VIRGL] ctx_destroy: timeout\\r\\n"); return false; }"""
assert OLD_DESTROY in s, "ctx_destroy body anchor not found"
s = s.replace(OLD_DESTROY, NEW_DESTROY)

open(P, "w").write(s)
print("o159 virgl probe layout fix applied")
