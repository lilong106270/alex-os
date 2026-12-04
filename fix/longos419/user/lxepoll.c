/* O47: poll/epoll/eventfd/timerfd/futex test, single process.
 * A loopback TCP pair (listener on 5007), a UDP socket pair, an
 * eventfd and a timerfd are driven through poll() and epoll (level and
 * edge triggered), then futex WAIT/WAKE semantics are checked.
 * Exit codes: 11 setup, 12 poll, 13 epoll setup, 14 epoll events,
 * 15 eventfd, 16 timerfd, 17 futex. */
typedef unsigned long u64;
typedef long i64;
typedef unsigned char u8;
typedef unsigned int u32;
static i64 sys3(i64 n, i64 a, i64 b, i64 c){
    i64 r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
    return r;
}
static i64 sys6(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e, i64 f){
    i64 r; register i64 r10 __asm__("r10") = d; register i64 r8 __asm__("r8") = e; register i64 r9 __asm__("r9") = f;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return r;
}
static i64 sys1(i64 n, i64 a){ return sys3(n, a, 0, 0); }
static void out(const char* s, u64 n){ sys3(1, 1, (i64)s, (i64)n); }
static void mksa(u8* sa, unsigned a, unsigned b, unsigned c, unsigned d, unsigned port){
    sa[0] = 2; sa[1] = 0;
    sa[2] = (u8)(port >> 8); sa[3] = (u8)(port & 0xFF);
    sa[4] = (u8)a; sa[5] = (u8)b; sa[6] = (u8)c; sa[7] = (u8)d;
    for(int i = 8; i < 16; i++) sa[i] = 0;
}
struct pollfd { int fd; short events; short revents; };
struct epev { u32 events; u64 data; } __attribute__((packed));
static const char startmsg[] = "LXEPOLL START\n";
static const char okmsg[]    = "LXEPOLL OK\n";
static int poll1(i64 fd, short ev){
    struct pollfd p; p.fd = (int)fd; p.events = ev; p.revents = 0;
    i64 n = sys3(7, (i64)&p, 1, 0);
    if(n < 0) return -100;
    return p.revents;
}
void _start(void){
    out(startmsg, sizeof(startmsg) - 1);
    static u8 sa[16];
    /* --- TCP pair over loopback --- */
    i64 srv = sys3(41, 2, 1, 0); if(srv < 0) sys1(60, 11);
    mksa(sa, 0, 0, 0, 0, 5007);
    if(sys3(49, srv, (i64)sa, 16)) sys1(60, 11);
    if(sys3(50, srv, 4, 0)) sys1(60, 11);
    if(poll1(srv, 1) != 0) sys1(60, 12);                       /* nothing pending yet */
    i64 cli = sys3(41, 2, 1, 0); if(cli < 0) sys1(60, 11);
    mksa(sa, 127, 0, 0, 1, 5007);
    if(sys3(42, cli, (i64)sa, 16)) sys1(60, 11);
    if(poll1(srv, 1) != 1) sys1(60, 12);                       /* listener readable */
    i64 acc = sys3(43, srv, 0, 0); if(acc < 0) sys1(60, 11);
    /* --- UDP pair --- */
    i64 u = sys3(41, 2, 2, 0); if(u < 0) sys1(60, 11);
    mksa(sa, 0, 0, 0, 0, 5001);
    if(sys3(49, u, (i64)sa, 16)) sys1(60, 11);
    i64 v = sys3(41, 2, 2, 0); if(v < 0) sys1(60, 11);
    /* --- eventfd --- */
    i64 efd = sys3(290, 0, 0, 0); if(efd < 0) sys1(60, 15);
    if(poll1(efd, 1) != 0) sys1(60, 15);
    /* --- poll readiness dance --- */
    if(poll1(acc, 1) != 0) sys1(60, 12);
    if(sys3(1, cli, (i64)"Z", 1) != 1) sys1(60, 12);
    if(poll1(acc, 1) != 1) sys1(60, 12);
    char ch; if(sys3(0, acc, (i64)&ch, 1) != 1 || ch != 'Z') sys1(60, 12);
    if(poll1(u, 1) != 0) sys1(60, 12);
    mksa(sa, 127, 0, 0, 1, 5001);
    if(sys6(44, v, (i64)"EV", 2, 0, (i64)sa, 16) != 2) sys1(60, 12);
    if(poll1(u, 1) != 1) sys1(60, 12);
    u64 evv = 7;
    if(sys3(1, efd, (i64)&evv, 8) != 8) sys1(60, 15);
    if(poll1(efd, 1) != 1) sys1(60, 15);
    evv = 0;
    if(sys3(0, efd, (i64)&evv, 8) != 8 || evv != 7) sys1(60, 15);
    if(poll1(efd, 1) != 0) sys1(60, 15);
    /* --- epoll, level-triggered --- */
    i64 ep = sys3(291, 0, 0, 0); if(ep < 0) sys1(60, 13);
    struct epev e; struct epev out_evs[4];
    e.events = 1; e.data = 0xAC;
    if(sys6(233, ep, 1, acc, (i64)&e, 0, 0)) sys1(60, 13);
    e.events = 1; e.data = 0xDD;
    if(sys6(233, ep, 1, u, (i64)&e, 0, 0)) sys1(60, 13);
    e.events = 1; e.data = 0xEF;
    if(sys6(233, ep, 1, efd, (i64)&e, 0, 0)) sys1(60, 13);
    /* u still holds its datagram from the poll dance: LT must report it */
    i64 n = sys6(232, ep, (i64)out_evs, 4, 0, 0, 0);
    if(!(n == 1 && out_evs[0].data == 0xDD)) sys1(60, 14);
    char b2[4];
    if(sys3(0, u, (i64)b2, 4) != 2) sys1(60, 14);                    /* drain datagram */
    if(sys6(232, ep, (i64)out_evs, 4, 0, 0, 0) != 0) sys1(60, 14);
    /* fire all three, one wait must report all three tags */
    if(sys3(1, cli, (i64)"Q", 1) != 1) sys1(60, 14);
    if(sys6(44, v, (i64)"EV", 2, 0, (i64)sa, 16) != 2) sys1(60, 14);
    evv = 3; if(sys3(1, efd, (i64)&evv, 8) != 8) sys1(60, 14);
    n = sys6(232, ep, (i64)out_evs, 4, 2000, 0, 0);
    if(n != 3) sys1(60, 14);
    { int seen = 0;
      for(int i = 0; i < 3; i++){
        if(out_evs[i].data == 0xAC) seen |= 1;
        if(out_evs[i].data == 0xDD) seen |= 2;
        if(out_evs[i].data == 0xEF) seen |= 4;
      }
      if(seen != 7) sys1(60, 14); }
    /* --- epoll, edge-triggered on a fresh eventfd --- */
    i64 ef2 = sys3(290, 0, 0, 0); if(ef2 < 0) sys1(60, 15);
    e.events = 1 | 0x80000000u; e.data = 0xE7;
    if(sys6(233, ep, 1, ef2, (i64)&e, 0, 0)) sys1(60, 13);
    evv = 1; if(sys3(1, ef2, (i64)&evv, 8) != 8) sys1(60, 15);
    n = sys6(232, ep, (i64)out_evs, 4, 0, 0, 0);
    { int got = 0; for(int i = 0; i < n; i++) if(out_evs[i].data == 0xE7) got = 1;
      if(!got) sys1(60, 14); }
    n = sys6(232, ep, (i64)out_evs, 4, 0, 0, 0);                     /* still nonzero counter, ET: no repeat */
    { int got = 0; for(int i = 0; i < n; i++) if(out_evs[i].data == 0xE7) got = 1;
      if(got) sys1(60, 14); }
    /* --- timerfd --- */
    i64 tfd = sys3(283, 0, 0, 0); if(tfd < 0) sys1(60, 16);
    static u64 its[4]; its[0] = 0; its[1] = 0; its[2] = 0; its[3] = 100000000ULL;   /* value 100ms */
    if(sys6(286, tfd, 0, (i64)its, 0, 0, 0)   /* 286 = timerfd_settime; the old 297 was a wrong number kept alive by a kernel alias, both fixed 2026-10-26 */) sys1(60, 16);
    if(poll1(tfd, 1) != 0) sys1(60, 16);
    { struct pollfd p; p.fd = (int)tfd; p.events = 1; p.revents = 0;
      if(sys3(7, (i64)&p, 1, 2000) != 1 || !(p.revents & 1)) sys1(60, 16); }
    u64 fires = 0;
    if(sys3(0, tfd, (i64)&fires, 8) != 8 || fires != 1) sys1(60, 16);
    /* --- futex --- */
    static volatile u32 word;
    word = 5;
    if(sys6(202, (i64)&word, 0, 6, 0, 0, 0) != -11) sys1(60, 17);   /* WAIT, val mismatch -> EAGAIN */
    static u64 ts[2]; ts[0] = 0; ts[1] = 100000000ULL;               /* 100ms */
    i64 fr = sys6(202, (i64)&word, 0, 5, (i64)ts, 0, 0);
    if(fr != -110) sys1(60, 17);                                     /* WAIT matching -> ETIMEDOUT */
    if(sys6(202, (i64)&word, 1, 1, 0, 0, 0) != 0) sys1(60, 17);      /* WAKE */
    out(okmsg, sizeof(okmsg) - 1);
    sys1(60, 0);
    for(;;){}
}
