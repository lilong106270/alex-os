/* O32: account persistence + verification — see accounts.h. */
#include "accounts.h"
#include "imap.h"
#include "vfs.h"
#include "serial.h"

account_t g_account;
bool acct_last_done, acct_last_ok;
u32  acct_last_exists;
char acct_last_err[16];
static bool loaded;

static u32 slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static void scopy(char *dst, const char *src, u32 cap) {
    u32 i = 0; while (src[i] && i + 1 < cap) { dst[i] = src[i]; i++; } dst[i] = 0;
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
static bool kv_u16(const char *buf, const char *key, u16 *out) {
    char tmp[8];
    if (!kv_str(buf, key, tmp, sizeof tmp)) return false;
    u32 v = 0;
    for (u32 i = 0; tmp[i]; i++) { if (tmp[i] < '0' || tmp[i] > '9') return false; v = v * 10 + (u32)(tmp[i] - '0'); }
    *out = (u16)v;
    return true;
}

bool accounts_load(void) {
    if (loaded) return g_account.configured;
    char buf[512];
    int fd = vfs_open("/ACCOUNTS.TXT", VFS_O_RDONLY, 0);
    if (fd < 0) return false;   /* fs not mounted yet: caller retries */
    loaded = true;
    long n = vfs_read(fd, buf, sizeof(buf) - 1);
    vfs_close(fd);
    if (n <= 0) return false;
    buf[n] = 0;
    account_t a; a.configured = false; a.port = 143;
    a.email[0] = a.host[0] = a.user[0] = a.pass[0] = 0;
    kv_str(buf, "email", a.email, sizeof a.email);
    kv_str(buf, "host", a.host, sizeof a.host);
    kv_u16(buf, "port", &a.port);
    kv_str(buf, "user", a.user, sizeof a.user);
    kv_str(buf, "pass", a.pass, sizeof a.pass);
    if (a.email[0] && a.host[0] && a.user[0]) { a.configured = true; g_account = a; }
    return g_account.configured;
}

void accounts_save(void) {
    char buf[512]; u32 n = 0;
    if (g_account.configured) {
        const char *keys[4] = { "email=", "host=", "user=", "pass=" };
        const char *vals[4] = { g_account.email, g_account.host, g_account.user, g_account.pass };
        for (int k = 0; k < 4; k++) {
            const char *s = keys[k]; while (*s) buf[n++] = *s++;
            s = vals[k]; while (*s) buf[n++] = *s++;
            buf[n++] = '\n';
        }
        const char *s = "port="; while (*s) buf[n++] = *s++;
        char pb[8]; int pl = 0; u32 v = g_account.port;
        if (!v) pb[pl++] = '0';
        char rev[8]; int rl = 0; while (v) { rev[rl++] = (char)('0' + v % 10); v /= 10; }
        while (rl) pb[pl++] = rev[--rl];
        for (int i = 0; i < pl; i++) buf[n++] = pb[i];
        buf[n++] = '\n';
    }
    int fd = vfs_open("/ACCOUNTS.TXT", VFS_O_CREAT | VFS_O_WRONLY | VFS_O_TRUNC, 0644);
    if (fd >= 0) { vfs_write(fd, buf, n); vfs_close(fd); }
    serial_text("[ACCT] saved configured="); serial_hex32(g_account.configured ? 1 : 0); serial_text("\r\n");
}

void accounts_set(const char *email, const char *host, u16 port,
                  const char *user, const char *pass) {
    scopy(g_account.email, email, sizeof g_account.email);
    scopy(g_account.host, host, sizeof g_account.host);
    g_account.port = port ? port : 143;
    scopy(g_account.user, user, sizeof g_account.user);
    scopy(g_account.pass, pass, sizeof g_account.pass);
    g_account.configured = true;
    loaded = true;
    acct_last_done = false;
}

void accounts_clear(void) {
    g_account.configured = false;
    g_account.email[0] = g_account.host[0] = g_account.user[0] = g_account.pass[0] = 0;
    acct_last_done = false;
    accounts_save();
}

void accounts_verify(void) {
    if (!g_account.configured) return;
    u32 ex = 0;
    const char *err = imap_verify(g_account.host, g_account.port,
                                  g_account.user, g_account.pass, &ex);
    acct_last_done = true;
    acct_last_ok = err == 0;
    acct_last_exists = ex;
    acct_last_err[0] = 0;
    if (err) scopy(acct_last_err, err, sizeof acct_last_err);
}
