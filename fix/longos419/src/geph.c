/* O52/O53: Geph supervisor + secret-key store — see geph.h.
   Serial logs carry state transitions only, never the key. */
#include "geph.h"
#include "geph_yaml.h"
#include "vfs.h"
#include "serial.h"
#include "process.h"
#include "sched.h"
#include "net.h"

static char cfg_key_v[48];
static bool load_latched;
static bool configured_v;

static int  g_tid = -1;
static int  g_state = GEPH_OFF;
static int  g_exit_code;
static bool g_stopping;

static u32 slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static void scopy(char *dst, const char *src, u32 cap) {
    u32 i = 0; while (src[i] && i + 1 < cap) { dst[i] = src[i]; i++; } dst[i] = 0;
}
static u32 sappend(char *dst, u32 n, const char *src) {
    u32 i = 0; while (src[i]) dst[n++] = src[i++];
    dst[n] = 0; return n;
}
/* Find "key=value\n" in buf; copy value (without newline) to out. */
static bool kv_str(const char *buf, const char *key, char *out, u32 cap) {
    u32 kl = slen(key);
    for (const char *p = buf; *p; p++) {
        if (p != buf && p[-1] != '\n') continue;
        u32 i = 0;
        while (i < kl && p[i] == key[i]) i++;
        if (i == kl && p[i] == '=') {
            const char *v = p + kl + 1;
            u32 n = 0;
            while (v[n] && v[n] != '\n' && v[n] != '\r' && n + 1 < cap) { out[n] = v[n]; n++; }
            out[n] = 0;
            return n > 0;
        }
    }
    return false;
}

bool geph_config_load(void) {
    if (load_latched) return configured_v;
    char buf[256];
    int fd = vfs_open("/GEPH.CFG", VFS_O_RDONLY, 0);
    if (fd < 0) return false;   /* fs not mounted yet, or no config yet: retry later */
    load_latched = true;
    long n = vfs_read(fd, buf, sizeof(buf) - 1);
    vfs_close(fd);
    if (n <= 0) { configured_v = false; return false; }
    buf[n] = 0;
    char k[48]; k[0] = 0;
    kv_str(buf, "key", k, sizeof k);
    if (k[0]) {
        scopy(cfg_key_v, k, sizeof cfg_key_v);
        configured_v = true;
    }
    return configured_v;
}

void geph_config_save(const char *key) {
    scopy(cfg_key_v, key, sizeof cfg_key_v);
    configured_v = cfg_key_v[0] != 0;
    load_latched = true;
    char buf[80]; u32 n = 0;
    n = sappend(buf, n, "key="); n = sappend(buf, n, cfg_key_v); buf[n++] = '\n';
    buf[n] = 0;
    int fd = vfs_open("/GEPH.CFG", VFS_O_CREAT | VFS_O_WRONLY | VFS_O_TRUNC, 0644);
    if (fd >= 0) { vfs_write(fd, buf, n); vfs_close(fd); }
    serial_text("[GEPH] config saved\r\n");
}

bool geph_configured(void) { geph_config_load(); return configured_v; }
const char *geph_key(void) { geph_config_load(); return cfg_key_v; }

bool geph_binary_present(void) {
    int fd = vfs_open("/GEPH.BIN", VFS_O_RDONLY, 0);
    if (fd < 0) return false;
    vfs_close(fd);
    return true;
}

/* Assemble /GEPH5.YML from the official template (geph_yaml.h) with
   the cache path and the secret key substituted in, and write it to
   the volume root. The template's long file names are not an issue:
   this file itself has an 8.3 name. The credential cache lives in
   the pre-made /CACHE directory under a short name — sqlite will
   still make G5CACHE.DB-wal/-shm sidecars with LFNs inside it,
   which the FAT layer has supported since the O51 path work. */
static bool write_yaml(void) {
    static char y[2304]; u32 n = 0;
    n = sappend(y, n, GEPH_YAML_PRE);
    n = sappend(y, n, "/CACHE/G5CACHE.DB");
    n = sappend(y, n, GEPH_YAML_MID);
    n = sappend(y, n, cfg_key_v);
    n = sappend(y, n, GEPH_YAML_POST);
    int fd = vfs_open("/GEPH5.YML", VFS_O_CREAT | VFS_O_WRONLY | VFS_O_TRUNC, 0644);
    if (fd < 0) return false;
    long w = vfs_write(fd, y, n);
    vfs_close(fd);
    return w == (long)n;
}

bool geph_start(void) {
    if (g_tid >= 0) return true;
    if (!geph_config_load()) return false;
    if (!write_yaml()) { serial_text("[GEPH] config write failed\r\n"); return false; }
    serial_text("[GEPH] config written\r\n");
    /* argv[0] is the first token, same convention as the shell's lxrun. */
    const char *args = "/GEPH.BIN --config /GEPH5.YML";
    int tid = process_spawn_linux_path("/GEPH.BIN", args);
    if (tid < 0) { serial_text("[GEPH] spawn failed\r\n"); return false; }
    g_tid = tid; g_state = GEPH_STARTING; g_stopping = false;
    serial_text("[GEPH] start\r\n");
    return true;
}

void geph_stop(void) {
    if (g_tid < 0) { g_state = GEPH_OFF; return; }
    g_stopping = true;
    serial_text("[GEPH] stop requested\r\n");
    process_kill_linux(g_tid, 128 + 15);
}

void geph_poll(void) {
    if (g_tid < 0) return;
    u32 st = sched_state_of(g_tid);
    if (st == 2) {                       /* zombie: collect it */
        int code = 0;
        process_wait(g_tid, &code);
        g_exit_code = code;
        g_tid = -1;
        g_state = g_stopping ? GEPH_OFF : GEPH_EXITED;
        g_stopping = false;
        serial_text("[GEPH] exited code="); serial_hex32((u32)code); serial_text("\r\n");
        return;
    }
    if (st == 0) { g_tid = -1; g_state = GEPH_OFF; return; }   /* collected elsewhere */
    if (g_state == GEPH_STARTING && net_tcp_any_listen(9909)) {
        g_state = GEPH_ON;
        serial_text("[GEPH] socks5 up\r\n");
    }
}

int geph_status(void) { return g_state; }
int geph_exit_code(void) { return g_exit_code; }
