/* O44: Linux-ABI socket test — two simultaneous TCP connections to host
 * echo fixtures (10.0.2.2:7777 / :7778), interleaved send/recv to prove
 * per-connection demux, plus write/read on a socket fd. Freestanding,
 * raw syscalls, same style as lxhello.c. Exit codes mark the failed step:
 * 11/13 socket, 12/14 connect, 15 send, 16 recv mismatch, 17 write/read. */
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
/* sockaddr_in for 10.0.2.2:port — family(LE u16)=2, port BE, addr octets */
static void mksa(u8* sa, unsigned port){
    sa[0] = 2; sa[1] = 0;
    sa[2] = (u8)(port >> 8); sa[3] = (u8)(port & 0xFF);
    sa[4] = 10; sa[5] = 0; sa[6] = 2; sa[7] = 2;
    for(int i = 8; i < 16; i++) sa[i] = 0;
}
static const char startmsg[] = "LXSOCK START\n";
static const char okmsg[]    = "LXSOCK OK\n";
static const char m1[] = "PING123";
static const char m2[] = "PING456";
static const char m3[] = "W789";
void _start(void){
    out(startmsg, sizeof(startmsg) - 1);
    u8 sa[16]; char buf[32];
    i64 s1 = sys3(41, 2, 1, 0);                                   /* socket(AF_INET, SOCK_STREAM, 0) */
    if(s1 < 0) sys1(60, 11);
    mksa(sa, 7777);
    if(sys3(42, s1, (i64)sa, 16) != 0) sys1(60, 12);              /* connect */
    i64 s2 = sys3(41, 2, 1, 0);
    if(s2 < 0) sys1(60, 13);
    mksa(sa, 7778);
    if(sys3(42, s2, (i64)sa, 16) != 0) sys1(60, 14);
    if(sys6(44, s1, (i64)m1, 7, 0, 0, 0) != 7) sys1(60, 15);      /* sendto both first */
    if(sys6(44, s2, (i64)m2, 7, 0, 0, 0) != 7) sys1(60, 15);
    i64 n = sys6(45, s2, (i64)buf, 32, 0, 0, 0);                  /* recv in reverse order */
    if(n != 7 || !eq(buf, m2, 7)) sys1(60, 16);
    n = sys6(45, s1, (i64)buf, 32, 0, 0, 0);
    if(n != 7 || !eq(buf, m1, 7)) sys1(60, 16);
    if(sys3(1, s1, (i64)m3, 4) != 4) sys1(60, 17);                /* write/read on socket fd */
    n = sys3(0, s1, (i64)buf, 32);
    if(n != 4 || !eq(buf, m3, 4)) sys1(60, 17);
    sys1(3, s1); sys1(3, s2);
    out(okmsg, sizeof(okmsg) - 1);
    sys1(60, 0);
    for(;;){}
}
