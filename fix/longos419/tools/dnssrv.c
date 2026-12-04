/* dnssrv.c -- o208 test-only in-guest DNS server (LX process).
 *
 * The sandbox blocks all host-side UDP, so no DNS answer can ever
 * reach the guest from outside (run1/run2 proved it: the fake DNS
 * on 10.0.2.2:53 saw 0 queries, the guest resolver timed out and
 * stored negative entries). This server runs INSIDE the guest on
 * an LX UDP socket bound to :53 and answers the browser resolver's
 * queries via the guest's own UDP loopback (the shell sets
 * `dns 127.0.0.1`; net.c loopback delivers UDP to 127.0.0.1 into
 * net_udp_input, which demuxes by local port ahead of the uw
 * waiter). It daemonizes with fork(): the parent exits at once so
 * `lxrun /dnssrv` returns and the shell stays usable; the child
 * serves forever.
 *
 * Every query is printed as "DNSQ <qname>" on stdout (serial) so
 * the harness can count wire queries exactly.
 *
 * Answers (same mapping as the old host-side fake DNS):
 *   h1/h2.test    -> A 10.0.2.2 TTL 300
 *   h3.test       -> A 10.0.2.2 TTL 2
 *   bad.test      -> NXDOMAIN
 *   alias.test    -> CNAME h1.test + A 10.0.2.2 (same packet)
 *   alias2.test   -> CNAME h2.test only (cross-packet hop)
 *   e1..e17.test  -> A 10.0.2.2 TTL 300
 *   anything else -> NXDOMAIN
 *
 * Notes: the guest's recvfrom returns EAGAIN after a 300-tick
 * wait (net_udp_sock_recv timeout), so the receive loop retries
 * on EAGAIN; that wait sleeps in the kernel, it does not spin.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/in.h>

static unsigned char resp[1024];

static void put16(unsigned char *p, unsigned v) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)(v & 255); }
static void put32(unsigned char *p, unsigned long v) {
    p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)(v & 255);
}

static int enc_name(unsigned char *dst, const char *name) {
    int o = 0;
    const char *p = name;
    while (*p) {
        const char *dot = p;
        while (*dot && *dot != '.') dot++;
        int n = (int)(dot - p);
        dst[o++] = (unsigned char)n;
        memcpy(dst + o, p, (size_t)n);
        o += n;
        p = *dot ? dot + 1 : dot;
    }
    dst[o++] = 0;
    return o;
}

/* Parse qname at off into name (lowercased). Returns offset of the
 * root label, or -1 on error. */
static int parse_qname(const unsigned char *msg, int len, int off, char *name, int cap) {
    int n = 0;
    while (off < len && msg[off]) {
        if (msg[off] & 0xC0) return -1; /* no compression in queries */
        int ln = msg[off];
        if (off + 1 + ln > len) return -1;
        if (n + ln + 1 >= cap) return -1;
        if (n) name[n++] = '.';
        for (int i = 0; i < ln; i++) {
            char c = (char)msg[off + 1 + i];
            if (c >= 'A' && c <= 'Z') c += 32;
            name[n++] = c;
        }
        off += 1 + ln;
    }
    if (off >= len) return -1;
    name[n] = 0;
    return off;
}

static int build_response(const unsigned char *req, int reqlen, const char *qname) {
    char scratch[256];
    int qend = parse_qname(req, reqlen, 12, scratch, sizeof(scratch));
    if (qend < 0) return -1;
    /* question section = labels + root + qtype + qclass */
    int qlen = (qend + 1 + 4) - 12;
    if (qlen < 0 || 12 + qlen > reqlen) return -1;

    /* decide answers: (owner_ptr, type, ttl, rdata, rdata_len) */
    struct ans { int owner_ptr; int type; unsigned long ttl; unsigned char rd[64]; int rdlen; } a[2];
    int na = 0, rcode = 0;
    unsigned char ip4[4] = {10, 0, 2, 2};
    if (!strcmp(qname, "h1.test") || !strcmp(qname, "h2.test")) {
        a[0].owner_ptr = 1; a[0].type = 1; a[0].ttl = 300;
        memcpy(a[0].rd, ip4, 4); a[0].rdlen = 4; na = 1;
    } else if (!strcmp(qname, "h3.test")) {
        a[0].owner_ptr = 1; a[0].type = 1; a[0].ttl = 2;
        memcpy(a[0].rd, ip4, 4); a[0].rdlen = 4; na = 1;
    } else if (!strcmp(qname, "alias.test")) {
        a[0].owner_ptr = 1; a[0].type = 5; a[0].ttl = 300;
        a[0].rdlen = enc_name(a[0].rd, "h1.test");
        a[1].owner_ptr = 0; a[1].type = 1; a[1].ttl = 300;
        memcpy(a[1].rd, ip4, 4); a[1].rdlen = 4; na = 2;
    } else if (!strcmp(qname, "alias2.test")) {
        a[0].owner_ptr = 1; a[0].type = 5; a[0].ttl = 300;
        a[0].rdlen = enc_name(a[0].rd, "h2.test"); na = 1;
    } else if (qname[0] == 'e' && strstr(qname, ".test")) {
        int n = atoi(qname + 1);
        char tail[16];
        snprintf(tail, sizeof(tail), "%d.test", n);
        if (n >= 1 && n <= 17 && !strcmp(qname + 1, tail)) {
            a[0].owner_ptr = 1; a[0].type = 1; a[0].ttl = 300;
            memcpy(a[0].rd, ip4, 4); a[0].rdlen = 4; na = 1;
        } else {
            rcode = 3;
        }
    } else {
        rcode = 3;
    }

    int o = 0;
    resp[o++] = req[0]; resp[o++] = req[1];           /* id */
    put16(resp + o, 0x8180 | rcode); o += 2;          /* flags */
    put16(resp + o, 1); o += 2;                       /* qdcount */
    put16(resp + o, (unsigned)na); o += 2;            /* ancount */
    put16(resp + o, 0); o += 2;                       /* nscount */
    put16(resp + o, 0); o += 2;                       /* arcount */
    memcpy(resp + o, req + 12, (size_t)qlen); o += qlen; /* question */
    for (int i = 0; i < na; i++) {
        if (a[i].owner_ptr) {
            resp[o++] = 0xC0; resp[o++] = 0x0C;       /* pointer to qname */
        } else {
            /* alias A record: full "h1.test" labels as owner name */
            o += enc_name(resp + o, "h1.test");
        }
        put16(resp + o, (unsigned)a[i].type); o += 2;
        put16(resp + o, 1); o += 2;                   /* class IN */
        put32(resp + o, a[i].ttl); o += 4;
        put16(resp + o, (unsigned)a[i].rdlen); o += 2;
        memcpy(resp + o, a[i].rd, (size_t)a[i].rdlen); o += a[i].rdlen;
    }
    return o;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("DNSSRV starting\n");
    pid_t pid = fork();
    if (pid < 0) { printf("DNSSRV fork fail %d\n", errno); return 1; }
    if (pid > 0) { printf("DNSSRV parent exit\n"); return 0; }
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) { printf("DNSSRV socket fail %d\n", errno); return 1; }
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    sa.sin_port = htons(53);
    if (bind(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        printf("DNSSRV bind fail %d\n", errno);
        return 1;
    }
    printf("DNSSRV ready\n");
    unsigned char buf[1024];
    for (;;) {
        struct sockaddr_in src;
        socklen_t slen = sizeof(src);
        int n = recvfrom(s, buf, sizeof(buf), 0, (struct sockaddr *)&src, &slen);
        if (n < 0) {
            if (errno == EAGAIN) continue; /* 300-tick kernel wait, retry */
            printf("DNSSRV recv fail %d\n", errno);
            continue;
        }
        if (n < 12) continue;
        char qname[256];
        if (parse_qname(buf, n, 12, qname, sizeof(qname)) < 0) continue;
        printf("DNSQ %s\n", qname);
        int rlen = build_response(buf, n, qname);
        if (rlen < 0) continue;
        sendto(s, resp, (size_t)rlen, 0, (struct sockaddr *)&src, slen);
    }
    return 0;
}
