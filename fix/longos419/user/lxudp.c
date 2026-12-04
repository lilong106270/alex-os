/* O44 step 2: Linux-ABI UDP socket test, single process. Sockets A
 * (port 5001) and B (port 5002) talk to each other via the stack's
 * loopback delivery (destination = own address 10.0.2.15): sendto,
 * recvfrom with source-address fill (verified, then used as the reply
 * destination), demux by local port, plus an unbound socket C whose
 * first send implicitly binds an ephemeral port. Freestanding raw
 * syscalls, -mno-sse like lxsock. Exit codes mark the failing step:
 * 11 socket, 12 bind, 13 sendto, 14 recv/payload, 15 source addr. */
typedef unsigned long u64;
typedef long i64;
typedef unsigned char u8;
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
static int eq(const char* a, const char* b, u64 n){ for(u64 i = 0; i < n; i++) if(a[i] != b[i]) return 0; return 1; }
static void mksa(u8* sa, unsigned port){
    sa[0] = 2; sa[1] = 0;
    sa[2] = (u8)(port >> 8); sa[3] = (u8)(port & 0xFF);
    sa[4] = 10; sa[5] = 0; sa[6] = 2; sa[7] = 15;
    for(int i = 8; i < 16; i++) sa[i] = 0;
}
static const char startmsg[] = "LXUDP START\n";
static const char okmsg[]    = "LXUDP OK\n";
static const char mx[] = "UDPX";
static const char my[] = "UDPY";
static const char mz[] = "UDPZ";
void _start(void){
    out(startmsg, sizeof(startmsg) - 1);
    static u8 sa[16];
    char buf[64];
    u8 from[16];
    i64 sA = sys3(41, 2, 2, 0);
    if(sA < 0) sys1(60, 11);
    mksa(sa, 5001);
    { u8 bnd[16]; for(int i = 0; i < 16; i++) bnd[i] = 0; bnd[0] = 2; bnd[2] = (5001 >> 8); bnd[3] = (5001 & 0xFF);
      if(sys3(49, sA, (i64)bnd, 16) != 0) sys1(60, 12); }
    i64 sB = sys3(41, 2, 2, 0);
    if(sB < 0) sys1(60, 11);
    { u8 bnd[16]; for(int i = 0; i < 16; i++) bnd[i] = 0; bnd[0] = 2; bnd[2] = (5002 >> 8); bnd[3] = (5002 & 0xFF);
      if(sys3(49, sB, (i64)bnd, 16) != 0) sys1(60, 12); }
    i64 sC = sys3(41, 2, 2, 0);
    if(sC < 0) sys1(60, 11);
    mksa(sa, 5002);                                       /* A -> B */
    if(sys6(44, sA, (i64)mx, 4, 0, (i64)sa, 16) != 4) sys1(60, 13);
    unsigned flen = 16;
    i64 n = sys6(45, sB, (i64)buf, 64, 0, (i64)from, (i64)&flen);
    out("RXB ", 4); if(n > 0) out(buf, (u64)(n > 8 ? 8 : n)); out("\n", 1);
    if(n != 4 || !eq(buf, mx, 4)) sys1(60, 14);
    if(!(from[0] == 2 && from[2] == (5001 >> 8) && from[3] == (5001 & 0xFF) &&
         from[4] == 10 && from[5] == 0 && from[6] == 2 && from[7] == 15)) sys1(60, 15);
    if(sys6(44, sB, (i64)my, 4, 0, (i64)from, 16) != 4) sys1(60, 13);   /* B replies to source */
    flen = 16;
    n = sys6(45, sA, (i64)buf, 64, 0, (i64)from, (i64)&flen);
    out("RXA ", 4); if(n > 0) out(buf, (u64)(n > 8 ? 8 : n)); out("\n", 1);
    if(n != 4 || !eq(buf, my, 4)) sys1(60, 14);
    if(!(from[2] == (5002 >> 8) && from[3] == (5002 & 0xFF))) sys1(60, 15);
    mksa(sa, 5001);                                       /* C (unbound) -> A */
    if(sys6(44, sC, (i64)mz, 4, 0, (i64)sa, 16) != 4) sys1(60, 13);
    n = sys6(45, sA, (i64)buf, 64, 0, 0, 0);
    out("RXC ", 4); if(n > 0) out(buf, (u64)(n > 8 ? 8 : n)); out("\n", 1);
    if(n != 4 || !eq(buf, mz, 4)) sys1(60, 14);
    sys1(3, sA); sys1(3, sB); sys1(3, sC);
    out(okmsg, sizeof(okmsg) - 1);
    sys1(60, 0);
    for(;;){}
}
