/* firmware.c - s98 P7 firmware loading channel (see firmware.h). */
#include "firmware.h"
#include "fs.h"
#include "memory.h"
#include "serial.h"
#include "sha256.h"

const char *firmware_status_str(fw_status_t s){
    switch(s){
    case FW_OK: return "ok";
    case FW_ERR_NAME: return "bad-name";
    case FW_ERR_NOTFOUND: return "not-found";
    case FW_ERR_TOOBIG: return "too-big";
    case FW_ERR_HASH: return "hash-mismatch";
    case FW_ERR_NOMEM: return "no-memory";
    }
    return "?";
}

static void fw_log(const char *name, fw_status_t s, u64 size,
                   const u8 *digest){
    serial_text("[FW] load /firmware/");
    serial_text(name ? name : "(null)");
    serial_text(" status=");
    serial_text(firmware_status_str(s));
    serial_text(" size=0x");
    serial_hex32((u32)size);
    if(digest){
        char hex[65];
        sha256_hex(digest, hex);
        serial_text(" sha256=");
        serial_text(hex);
    }
    serial_text("\r\n");
}

fw_status_t firmware_load(const char *name, u32 max_bytes,
                          const u8 *expect_sha256,
                          u8 **out_buf, u32 *out_len,
                          u8 out_sha256[32]){
    if(out_buf) *out_buf = 0;
    if(out_len) *out_len = 0;
    if(!name || !out_buf || !out_len){ fw_log(name, FW_ERR_NAME, 0, 0); return FW_ERR_NAME; }
    /* Bare filename only: no separators, no dot-dot, bounded. */
    u32 nlen = 0;
    for(const char *p = name; *p; p++, nlen++){
        if(*p == '/' || *p == '\\'){ fw_log(name, FW_ERR_NAME, 0, 0); return FW_ERR_NAME; }
        if(p[0] == '.' && p[1] == '.'){ fw_log(name, FW_ERR_NAME, 0, 0); return FW_ERR_NAME; }
    }
    if(nlen == 0 || nlen > 96){ fw_log(name, FW_ERR_NAME, 0, 0); return FW_ERR_NAME; }
    u32 cap = max_bytes ? max_bytes : FIRMWARE_MAX_BYTES;
    if(cap > FIRMWARE_MAX_BYTES) cap = FIRMWARE_MAX_BYTES;

    char path[112];
    const char *pre = "/firmware/";
    u32 x = 0;
    while(pre[x]){ path[x] = pre[x]; x++; }
    for(u32 i = 0; i < nlen; i++) path[x++] = name[i];
    path[x] = 0;

    bool is_dir = false;
    u64 size = 0;
    if(!fs_path_info64(path, &is_dir, &size) || is_dir){
        fw_log(name, FW_ERR_NOTFOUND, 0, 0);
        return FW_ERR_NOTFOUND;
    }
    if(size == 0 || size > cap){
        fw_log(name, FW_ERR_TOOBIG, size, 0);
        return FW_ERR_TOOBIG;
    }
    u8 *buf = (u8*)kmalloc(size);
    if(!buf){ fw_log(name, FW_ERR_NOMEM, size, 0); return FW_ERR_NOMEM; }
    u64 got = 0;
    if(!fs_read_file(path, buf, size, &got) || got != size){
        kfree(buf);
        fw_log(name, FW_ERR_NOTFOUND, size, 0);
        return FW_ERR_NOTFOUND;
    }
    u8 digest[32];
    sha256_ctx c;
    sha256_init(&c);
    sha256_update(&c, buf, size);
    sha256_final(&c, digest);
    if(expect_sha256){
        bool same = true;
        for(int i = 0; i < 32; i++) if(digest[i] != expect_sha256[i]) same = false;
        if(!same){
            kfree(buf);
            fw_log(name, FW_ERR_HASH, size, digest);
            return FW_ERR_HASH;
        }
    }
    if(out_sha256) for(int i = 0; i < 32; i++) out_sha256[i] = digest[i];
    *out_buf = buf;
    *out_len = (u32)size;
    fw_log(name, FW_OK, size, digest);
    return FW_OK;
}

u32 firmware_selftest(void){
    u32 pass = 0;
    u8 *buf = 0; u32 len = 0; u8 digest[32];
    if(firmware_load("s98test.bin", 65536, 0, &buf, &len, digest) == FW_OK && len > 0){
        pass++;
        /* Round-trip: reload with the digest as expectation. */
        u8 *b2 = 0; u32 l2 = 0;
        if(firmware_load("s98test.bin", 65536, digest, &b2, &l2, 0) == FW_OK && l2 == len)
            pass++;
        if(b2) kfree(b2);
        kfree(buf);
    }
    u8 *b3 = 0; u32 l3 = 0;
    if(firmware_load("s98-missing.bin", 65536, 0, &b3, &l3, 0) == FW_ERR_NOTFOUND && !b3)
        pass++;
    u8 *b4 = 0; u32 l4 = 0;
    if(firmware_load("s98test.bin", 4, 0, &b4, &l4, 0) == FW_ERR_TOOBIG && !b4)
        pass++;
    serial_text("[FW] selftest pass=0x");
    serial_hex32(pass);
    serial_text("/4\r\n");
    return pass;
}
