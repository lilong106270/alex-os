/* Alex OS native ABI probe (developer platform N3). No libc: raw
   int 0x80 syscalls. Exercises the native socket calls (60-68), the
   socket branches of read/write/close, and the G11 fd bound.
   Modes (argv[1], self-spawned via syscall 10):
     (none)  orchestrator: t1 TCP echo across two processes (with the
             t4 poll checks inside), t2 UDP round trip, t3 DNS via an
             in-guest native DNS server, t5 fd/slot reuse
     tsrv    TCP echo server on 127.0.0.1:41201 (greeting, PING->PONG,
             one trailing write() byte)
     usvr    UDP echo server on 127.0.0.1:41202 (two datagrams)
     dsvr    DNS server on UDP :53 - answers h1.test with A 10.0.2.2,
             everything else NXDOMAIN (the harness sets `dns 127.0.0.1`)
   Output goes to fd 1 (the tty mirrors to serial). */
typedef unsigned long u64;
typedef unsigned int u32;
typedef long i64;

static i64 sys1(u64 n, u64 a) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory");
    return r;
}
static i64 sys2(u64 n, u64 a, u64 b) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b) : "memory");
    return r;
}
static i64 sys3(u64 n, u64 a, u64 b, u64 c) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
static void puts1(const char *s) {
    u64 n = 0;
    while (s[n]) n++;
    sys3(1, 1, (u64)s, n);
}
static void putdec(u64 v) {
    char buf[24];
    int i = 23;
    buf[23] = 0;
    if (!v) buf[--i] = '0';
    while (v) { buf[--i] = (char)('0' + v % 10); v /= 10; }
    puts1(buf + i);
}
static void puthex8(u64 v) {
    char buf[9];
    const char *h = "0123456789abcdef";
    for (int i = 7; i >= 0; i--) { buf[i] = h[v & 15]; v >>= 4; }
    buf[8] = 0;
    puts1(buf);
}
static int streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static int memeq(const char *a, const char *b, u64 n) {
    for (u64 i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return 1;
}
static void fail(const char *tag, const char *stage) {
    puts1(tag);
    puts1(" FAIL ");
    puts1(stage);
    puts1("\n");
    sys1(0, 3);
    __builtin_unreachable();
}
static i64 wait_loop(i64 tid) {
    for (int i = 0; i < 200000; i++) {
        i64 r = sys1(11, (u64)tid);
        if (r != -2) return r;
        sys1(8, 1); /* sleep 1 tick */
    }
    return -999;
}
/* Accumulate exactly `want` bytes via read(); read()==0 is the socket
   branch's internal-timeout report, so retry a bounded number of times. */
static int read_full(i64 fd, char *buf, u64 want) {
    u64 got = 0;
    for (int tries = 0; tries < 300 && got < want; tries++) {
        i64 n = sys3(5, (u64)fd, (u64)(buf + got), want - got);
        if (n < 0) return -1;
        if (n == 0) { sys1(8, 5); continue; }
        got += (u64)n;
    }
    return got == want ? 0 : -1;
}

#define LO 0x7F000001u          /* 127.0.0.1 */
#define TCP_PORT 41201
#define UDP_PORT 41202

struct sendto_req { u32 port; u32 pad; u64 buf; u64 len; };
struct recv_blk { u64 buf; u64 cap; u64 timeout_ticks; u64 out; };
struct pollfd { int fd; int events; int revents; int pad; };

/* ---------------- TCP echo server ---------------- */
static void mode_tsrv(void) {
    i64 fd = sys1(60, 1);
    if (fd < 0) fail("SOCKT", "socket");
    if (sys2(62, (u64)fd, TCP_PORT) != 0) fail("SOCKT", "bind");
    if (sys1(63, (u64)fd) != 0) fail("SOCKT", "listen");
    i64 c = sys2(64, (u64)fd, 6000);
    if (c < 0) fail("SOCKT", "accept");
    if (sys3(1, (u64)c, (u64)"SOCK-HI", 7) != 7) fail("SOCKT", "greeting");
    char buf[64];
    if (read_full(c, buf, 15) != 0) fail("SOCKT", "readreq");
    if (!memeq(buf, "PING-0123456789", 15)) fail("SOCKT", "reqbytes");
    if (sys3(1, (u64)c, (u64)"PONG-0123456789", 15) != 15) fail("SOCKT", "resp");
    if (read_full(c, buf, 1) != 0) fail("SOCKT", "readz");
    if (buf[0] != 'Z') fail("SOCKT", "zbyte");
    puts1("SOCKT srv ok\n");
    sys1(6, (u64)c);
    sys1(6, (u64)fd);
    sys1(0, 0);
}

/* ---------------- UDP echo server ---------------- */
static void mode_usvr(void) {
    i64 fd = sys1(60, 2);
    if (fd < 0) fail("SOCKU", "socket");
    if (sys2(62, (u64)fd, UDP_PORT) != 0) fail("SOCKU", "bind");
    char buf[64];
    for (int round = 0; round < 2; round++) {
        u32 src[2] = {0, 0};
        struct recv_blk rb = { (u64)buf, 64, 6000, (u64)src };
        i64 n = sys2(66, (u64)fd, (u64)&rb);
        if (n != 6) fail("SOCKU", "recv");
        if (!memeq(buf, round ? "UDAT-2" : "UDAT-1", 6)) fail("SOCKU", "bytes");
        if (src[0] != LO) fail("SOCKU", "srcip");
        struct sendto_req sr = { (u32)src[1], 0, (u64)buf, 6 };
        if (sys3(65, (u64)fd, src[0], (u64)&sr) != 6) fail("SOCKU", "echo");
    }
    puts1("SOCKU srv ok\n");
    sys1(6, (u64)fd);
    sys1(0, 0);
}

/* ---------------- DNS server (UDP :53) ---------------- */
static void dput16(unsigned char *p, unsigned v) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)(v & 255); }
static void dput32(unsigned char *p, unsigned long v) {
    p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)(v & 255);
}
static void mode_dsvr(void) {
    i64 fd = sys1(60, 2);
    if (fd < 0) fail("SOCKD", "socket");
    if (sys2(62, (u64)fd, 53) != 0) fail("SOCKD", "bind");
    unsigned char q[512], resp[512];
    for (int round = 0; round < 2; round++) {
        u32 src[2] = {0, 0};
        struct recv_blk rb = { (u64)q, 512, 6000, (u64)src };
        i64 n = sys2(66, (u64)fd, (u64)&rb);
        if (n < 18) fail("SOCKD", "query");
        /* parse qname at offset 12 into a dotted lowercase string */
        char name[128];
        int ni = 0, off = 12;
        while (off < n && q[off]) {
            int ln = q[off];
            if (off + 1 + ln > n) fail("SOCKD", "qname");
            if (ni) name[ni++] = '.';
            for (int i = 0; i < ln; i++) {
                char ch = (char)q[off + 1 + i];
                if (ch >= 'A' && ch <= 'Z') ch += 32;
                name[ni++] = ch;
            }
            off += 1 + ln;
        }
        name[ni] = 0;
        int qend = off + 1 + 4;                 /* root + qtype + qclass */
        if (qend > n) fail("SOCKD", "qend");
        int good = streq(name, "h1.test");
        int o = 0;
        resp[o++] = q[0]; resp[o++] = q[1];     /* id (resolver checks it) */
        dput16(resp + o, 0x8180 | (good ? 0 : 3)); o += 2;
        dput16(resp + o, 1); o += 2;            /* qdcount */
        dput16(resp + o, good ? 1 : 0); o += 2; /* ancount */
        dput16(resp + o, 0); o += 2;
        dput16(resp + o, 0); o += 2;
        for (int i = 12; i < qend; i++) resp[o++] = q[i];
        if (good) {
            resp[o++] = 0xC0; resp[o++] = 0x0C; /* name pointer to offset 12 */
            dput16(resp + o, 1); o += 2;        /* type A */
            dput16(resp + o, 1); o += 2;        /* class IN */
            dput32(resp + o, 300); o += 4;      /* TTL */
            dput16(resp + o, 4); o += 2;        /* rdlen */
            resp[o++] = 10; resp[o++] = 0; resp[o++] = 2; resp[o++] = 2;
        }
        struct sendto_req sr = { (u32)src[1], 0, (u64)resp, (u64)o };
        if (sys3(65, (u64)fd, src[0], (u64)&sr) != o) fail("SOCKD", "answer");
        puts1("SOCKD answered\n");
    }
    sys1(6, (u64)fd);
    sys1(0, 0);
}

/* ---------------- orchestrator ---------------- */
void _start(u64 argc, char **argv) {
    const char *mode = (argc >= 2) ? argv[1] : "";
    if (streq(mode, "tsrv")) mode_tsrv();
    if (streq(mode, "usvr")) mode_usvr();
    if (streq(mode, "dsvr")) mode_dsvr();

    u64 q = (u64)sys1(28, 0);
    puts1("SOCKQ bits=0x");
    puthex8(q & 0xffffffffULL);
    puts1("\n");
    if (!(q & 2)) fail("SOCKQ", "bit1");

    char buf[64];
    i64 tid;

    /* ---- t1: TCP echo across two native processes (+ t4 poll) ---- */
    tid = sys3(10, 0, (u64)"/SOCKQ.ELF", (u64)"sockq tsrv");
    if (tid < 0) fail("SOCKQ", "t1-spawn");
    sys1(8, 100);
    i64 cfd = sys1(60, 1);
    if (cfd < 0) fail("SOCKQ", "t1-socket");
    puts1("SOCKQ t1 fd=");
    putdec((u64)cfd);
    puts1("\n");
    if (sys3(61, (u64)cfd, LO, TCP_PORT) != 0) fail("SOCKQ", "t1-connect");
    struct pollfd pf[1];
    pf[0].fd = (int)cfd; pf[0].events = 4; pf[0].revents = 0; pf[0].pad = 0;
    if (sys3(68, (u64)pf, 1, 200) != 1 || !(pf[0].revents & 4)) fail("SOCKQ", "t4-pollout");
    pf[0].events = 1; pf[0].revents = 0;
    if (sys3(68, (u64)pf, 1, 2000) != 1 || !(pf[0].revents & 1)) fail("SOCKQ", "t4-pollin");
    if (read_full(cfd, buf, 7) != 0) fail("SOCKQ", "t1-greeting");
    if (!memeq(buf, "SOCK-HI", 7)) fail("SOCKQ", "t1-greetbytes");
    pf[0].events = 1; pf[0].revents = 0;
    if (sys3(68, (u64)pf, 1, 30) != 0) fail("SOCKQ", "t4-polltimeout");
    puts1("SOCKQ t4 ok\n");
    {
        struct sendto_req sr = { 0, 0, (u64)"PING-0123456789", 15 };
        if (sys3(65, (u64)cfd, 0, (u64)&sr) != 15) fail("SOCKQ", "t1-sendto");
    }
    {
        u32 src[2] = {0, 0};
        struct recv_blk rb = { (u64)buf, 64, 2000, (u64)src };
        if (sys2(66, (u64)cfd, (u64)&rb) != 15) fail("SOCKQ", "t1-recvfrom");
        if (!memeq(buf, "PONG-0123456789", 15)) fail("SOCKQ", "t1-respbytes");
        if (src[0] != LO || src[1] != TCP_PORT) fail("SOCKQ", "t1-peer");
    }
    if (sys3(1, (u64)cfd, (u64)"Z", 1) != 1) fail("SOCKQ", "t1-write");
    if (sys1(6, (u64)cfd) != 0) fail("SOCKQ", "t1-close");
    if (wait_loop(tid) != 0) fail("SOCKQ", "t1-srvcode");
    puts1("SOCKQ t1 ok\n");

    /* ---- t2: UDP round trip (sendto/recvfrom, then connect+write/read) ---- */
    tid = sys3(10, 0, (u64)"/SOCKQ.ELF", (u64)"sockq usvr");
    if (tid < 0) fail("SOCKQ", "t2-spawn");
    sys1(8, 100);
    i64 ufd = sys1(60, 2);
    if (ufd < 0) fail("SOCKQ", "t2-socket");
    {
        struct sendto_req sr = { UDP_PORT, 0, (u64)"UDAT-1", 6 };
        if (sys3(65, (u64)ufd, LO, (u64)&sr) != 6) fail("SOCKQ", "t2-sendto");
        u32 src[2] = {0, 0};
        struct recv_blk rb = { (u64)buf, 64, 2000, (u64)src };
        if (sys2(66, (u64)ufd, (u64)&rb) != 6) fail("SOCKQ", "t2-recvfrom");
        if (!memeq(buf, "UDAT-1", 6)) fail("SOCKQ", "t2-bytes1");
        if (src[0] != LO || src[1] != UDP_PORT) fail("SOCKQ", "t2-src");
    }
    if (sys3(61, (u64)ufd, LO, UDP_PORT) != 0) fail("SOCKQ", "t2-connect");
    if (sys3(1, (u64)ufd, (u64)"UDAT-2", 6) != 6) fail("SOCKQ", "t2-write");
    if (read_full(ufd, buf, 6) != 0) fail("SOCKQ", "t2-read");
    if (!memeq(buf, "UDAT-2", 6)) fail("SOCKQ", "t2-bytes2");
    if (sys1(6, (u64)ufd) != 0) fail("SOCKQ", "t2-close");
    if (wait_loop(tid) != 0) fail("SOCKQ", "t2-srvcode");
    puts1("SOCKQ t2 ok\n");

    /* ---- t3: DNS through the in-guest native DNS server ---- */
    tid = sys3(10, 0, (u64)"/SOCKQ.ELF", (u64)"sockq dsvr");
    if (tid < 0) fail("SOCKQ", "t3-spawn");
    sys1(8, 100);
    {
        u32 ip = 0;
        if (sys2(67, (u64)"h1.test", (u64)&ip) != 0) fail("SOCKQ", "t3-resolve");
        puts1("SOCKQ t3 ip=");
        putdec((ip >> 24) & 255); puts1(".");
        putdec((ip >> 16) & 255); puts1(".");
        putdec((ip >> 8) & 255); puts1(".");
        putdec(ip & 255);
        puts1("\n");
        if (ip != 0x0A000202u) fail("SOCKQ", "t3-ip");
        if (sys2(67, (u64)"bad.test", (u64)&ip) != -1) fail("SOCKQ", "t3-nxdomain");
    }
    if (wait_loop(tid) != 0) fail("SOCKQ", "t3-srvcode");
    puts1("SOCKQ t3 ok\n");

    /* ---- t5: fd + net slot reuse after close ---- */
    {
        i64 f1 = sys1(60, 1);
        if (f1 < 0) fail("SOCKQ", "t5-sock1");
        if (sys1(6, (u64)f1) != 0) fail("SOCKQ", "t5-close1");
        i64 f2 = sys1(60, 1);
        if (f2 != f1) fail("SOCKQ", "t5-fdreuse");
        if (sys1(6, (u64)f2) != 0) fail("SOCKQ", "t5-close2");
        for (int k = 0; k < 10; k++) {
            i64 s = sys1(60, 1);
            if (s < 0) fail("SOCKQ", "t5-tcpslot");
            if (sys1(6, (u64)s) != 0) fail("SOCKQ", "t5-tcpclose");
        }
        for (int k = 0; k < 6; k++) {
            i64 s = sys1(60, 2);
            if (s < 0) fail("SOCKQ", "t5-udpslot");
            if (sys1(6, (u64)s) != 0) fail("SOCKQ", "t5-udpclose");
        }
    }
    puts1("SOCKQ t5 ok\n");

    puts1("SOCKQ DONE\n");
    sys1(0, 0);
}
