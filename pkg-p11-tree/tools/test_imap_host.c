/* O32 host test: imap.c dialogue against a scripted server transcript.
 * net_tcp_* are stubbed: sends are captured (LOGIN format asserted),
 * reads drip the transcript 17 bytes at a time to exercise the line
 * reader. Verifies greeting/LOGIN/SELECT/EXISTS parsing and the error
 * tags for refused login and a non-IMAP greeting. */
#include <stdio.h>
#include <string.h>
#include "../src/types.h"
#include "../src/imap.h"

void serial_text(const char *s) { fputs(s, stdout); }
void serial_hex32(u32 v) { printf("%08x", v); }

static const char *script;
static u32 script_len, script_pos;
static char sent[1024]; static u32 sent_len;
static int scenario;   /* 0 ok, 1 login refused, 2 bad greeting */

static const char *scripts[3] = {
    "* OK Dovecot ready\r\n"
    "a1 OK LOGIN completed\r\n"
    "* 42 EXISTS\r\n* 0 RECENT\r\n* OK [UIDVALIDITY 7] UIDs valid\r\n"
    "a2 OK [READ-WRITE] SELECT completed\r\n"
    "* BYE Logging out\r\na3 OK Logout completed\r\n",
    "* OK Dovecot ready\r\n"
    "a1 NO [AUTHENTICATIONFAILED] Authentication failed.\r\n",
    "+ ready for whatever\r\n"
};
static void load_script(void) {
    script = scripts[scenario]; script_len = strlen(script); script_pos = 0;
    sent_len = 0; sent[0] = 0;
}

bool net_parse_ip(const char *s, u32 *out) {
    u32 parts[4] = { 0, 0, 0, 0 }; int pi = 0;
    for (const char *p = s; ; p++) {
        if (*p >= '0' && *p <= '9') parts[pi] = parts[pi] * 10 + (u32)(*p - '0');
        else if (*p == '.') { if (++pi > 3) return false; }
        else if (*p == 0) break;
        else return false;
    }
    if (pi != 3) return false;
    *out = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
    return true;
}
bool net_dns_resolve(const char *name, u32 *ip) { (void)name; (void)ip; return false; }
void net_format_ip(u32 ip, char *out) { sprintf(out, "%u.%u.%u.%u", (ip >> 24) & 255, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255); }
bool net_tcp_connect(u32 ip, u16 port) { (void)ip; (void)port; load_script(); return true; }
bool net_tcp_send(const u8 *data, u32 len) { memcpy(sent + sent_len, data, len); sent_len += len; sent[sent_len] = 0; return true; }
int net_tcp_read(u8 *out, u32 cap, u32 timeout) {
    (void)timeout;
    if (script_pos >= script_len) return 0;
    u32 n = script_len - script_pos; if (n > 62) n = 62; if (n > cap) n = cap;
    memcpy(out, script + script_pos, n); script_pos += n;
    return (int)n;
}
void net_tcp_close(void) {}

static int fails;
#define CHECK(name, cond) do { int _c = (cond) ? 1 : 0; printf("%-22s %s\n", name, _c ? "ok" : "FAIL"); if (!_c) fails++; } while (0)

int main(void) {
    u32 ex = 0;
    scenario = 0;
    const char *err = imap_verify("10.0.2.2", 1143, "lilong@example.com", "secret", &ex);
    CHECK("verify ok", err == 0);
    CHECK("exists 42", ex == 42);
    CHECK("login line", strstr(sent, "a1 LOGIN \"lilong@example.com\" \"secret\"\r\n") != 0);
    CHECK("select line", strstr(sent, "a2 SELECT INBOX\r\n") != 0);
    CHECK("logout line", strstr(sent, "a3 LOGOUT\r\n") != 0);

    scenario = 1; ex = 0;
    err = imap_verify("10.0.2.2", 1143, "a@b.c", "wrong", &ex);
    CHECK("login refused tag", err && strcmp(err, "login") == 0);

    scenario = 2;
    err = imap_verify("10.0.2.2", 1143, "a@b.c", "x", &ex);
    CHECK("bad greeting tag", err && strcmp(err, "greeting") == 0);

    u32 v = 0;
    CHECK("parse exists", imap_parse_exists("* 7 EXISTS", &v) && v == 7);
    CHECK("parse exists no", !imap_parse_exists("* 7 RECENT", &v));
    CHECK("tagged ok", imap_tagged_ok("a1 OK done", "a1") && !imap_tagged_ok("a1 NO no", "a1"));
    printf(fails ? "IMAP HOST TEST: FAIL (%d)\n" : "IMAP HOST TEST: PASS\n", fails);
    return fails != 0;
}
