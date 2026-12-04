/* O32: IMAP verification client — see imap.h. Line-oriented, one
 * command at a time, every wait bounded. */
#include "imap.h"
#include "net.h"
#include "serial.h"

static bool starts(const char *s, const char *p) {
    while (*p) { if (*s++ != *p++) return false; }
    return true;
}

bool imap_tagged_ok(const char *line, const char *tag) {
    if (!starts(line, tag)) return false;
    const char *p = line; while (*tag) { p++; tag++; }
    return starts(p, " OK");
}

bool imap_parse_exists(const char *line, u32 *exists) {
    if (!starts(line, "* ")) return false;
    const char *p = line + 2;
    if (*p < '0' || *p > '9') return false;
    u32 v = 0;
    while (*p >= '0' && *p <= '9') { v = v * 10 + (u32)(*p - '0'); p++; }
    if (!starts(p, " EXISTS")) return false;
    *exists = v;
    return true;
}

/* ---- line reader over the TCP session ---- */
static char line_buf[512];
static u32 line_len;
static char chunk[256];
static char cur_line[512];   /* last line returned by read_line() */

static void reader_reset(void) { line_len = 0; }

/* Returns the line length (>=0, without CRLF), or -1 on error/timeout. */
static int read_line(u32 timeout_ticks) {
    /* Scan from 0 on entry: bytes left over from the previous line were
     * only scanned up to ITS newline, so a complete next line may already
     * sit in the buffer unscanned. Within this call the cursor stays
     * valid because appends only extend the tail. */
    u32 start = 0;
    for (;;) {
        for (u32 i = start; i < line_len; i++) {
            if (line_buf[i] == '\n') {
                u32 n = i;
                if (n && line_buf[n - 1] == '\r') n--;
                /* copy the line out BEFORE consuming: the consume step
                 * overwrites line_buf's head with the leftover bytes. */
                u32 c = n < sizeof(cur_line) - 1 ? n : sizeof(cur_line) - 1;
                for (u32 k = 0; k < c; k++) cur_line[k] = line_buf[k];
                cur_line[c] = 0;
                u32 rest = line_len - (i + 1);
                for (u32 k = 0; k < rest; k++) line_buf[k] = line_buf[i + 1 + k];
                line_len = rest;
                return (int)n;
            }
        }
        start = line_len;
        if (line_len >= sizeof(line_buf) - 1) return -1;
        int r = net_tcp_read((u8 *)chunk, sizeof(chunk), timeout_ticks);
        if (r <= 0) return -1;
        for (int k = 0; k < r && line_len < sizeof(line_buf) - 1; k++)
            line_buf[line_len++] = chunk[k];
    }
}

static bool send_str(const char *s) {
    u32 n = 0; while (s[n]) n++;
    return net_tcp_send((const u8 *)s, n);
}

/* Read lines until the tagged reply arrives; harvest EXISTS meanwhile.
 * 0 ok, 1 tagged non-OK, -1 transport/timeout. */
static int until_tagged(const char *tag, u32 *exists) {
    for (int i = 0; i < 40; i++) {
        int n = read_line(300);
        if (n < 0) return -1;
        if (exists) { u32 v; if (imap_parse_exists(cur_line, &v)) *exists = v; }
        if (starts(cur_line, tag)) return imap_tagged_ok(cur_line, tag) ? 0 : 1;
    }
    return -1;
}

static void quote_into(char *out, const char *in) {
    u32 n = 0; out[n++] = '"';
    while (*in && n < 120) {
        if (*in == '"' || *in == '\\') out[n++] = '\\';
        out[n++] = *in++;
    }
    out[n++] = '"'; out[n] = 0;
}

const char *imap_verify(const char *host, u16 port, const char *user,
                        const char *pass, u32 *exists) {
    u32 ip;
    if (!net_parse_ip(host, &ip) && !net_dns_resolve(host, &ip)) return "resolve";
    char is[16]; net_format_ip(ip, is);
    serial_text("[IMAP] connect "); serial_text(host); serial_text(" (");
    serial_text(is); serial_text("):"); serial_hex32(port); serial_text("\r\n");
    if (!net_tcp_connect(ip, port)) return "connect";
    reader_reset();
    const char *err = 0;
    int n = read_line(500);
    if (n < 0) err = "timeout";
    else if (!starts(cur_line, "* OK")) err = "greeting";
    if (!err) {
        static char cmd[384]; u32 m = 0;
        char qu[128], qp[128];
        quote_into(qu, user); quote_into(qp, pass);
        const char *a = "a1 LOGIN "; while (*a) cmd[m++] = *a++;
        const char *s = qu; while (*s) cmd[m++] = *s++;
        cmd[m++] = ' ';
        s = qp; while (*s) cmd[m++] = *s++;
        cmd[m++] = '\r'; cmd[m++] = '\n'; cmd[m] = 0;
        if (!send_str(cmd)) err = "timeout";
        else {
            int r = until_tagged("a1", 0);
            if (r < 0) err = "timeout"; else if (r > 0) err = "login";
        }
    }
    if (!err) {
        serial_text("[IMAP] login ok\r\n");
        if (!send_str("a2 SELECT INBOX\r\n")) err = "timeout";
        else {
            u32 ex = 0;
            int r = until_tagged("a2", &ex);
            if (r < 0) err = "timeout";
            else if (r > 0) err = "select";
            else { *exists = ex; serial_text("[IMAP] inbox n="); serial_hex32(ex); serial_text("\r\n"); }
        }
    }
    send_str("a3 LOGOUT\r\n");
    net_tcp_close();
    if (err) { serial_text("[IMAP] fail "); serial_text(err); serial_text("\r\n"); }
    return err;
}
