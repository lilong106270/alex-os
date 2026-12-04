/* O48: time/signals/pipe2/getcwd/getpeername/FIONBIO test.
 * NOTE: built WITHOUT -mno-sse on purpose. Process-entry ABI (what a
 * real Linux kernel guarantees, and what bionic's __linker_init
 * requires for its movaps frames): rsp is 16-byte aligned at _start
 * pointing at argc. _start nudges rsp by 8 so the C body sees normal
 * function-entry alignment for its SSE locals. (Pre-O59 this sample
 * asserted the opposite convention and the kernel humored it; real
 * binaries - musl ld.so, bionic linker64 - settled the question.)
 * Codes: 11 align, 12 clock, 13 sleep, 14 cwd, 15 pipe, 16 signals,
 * 17 peername, 18 fionbio, 19 affinity/sysinfo. */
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
static const char startmsg[] = "LXMISC START\n";
static const char okmsg[]    = "LXMISC OK\n";
struct pollfd { int fd; short events; short revents; };
static void mksa(u8* sa, unsigned a, unsigned b, unsigned c, unsigned d, unsigned port){
    sa[0] = 2; sa[1] = 0;
    sa[2] = (u8)(port >> 8); sa[3] = (u8)(port & 0xFF);
    sa[4] = (u8)a; sa[5] = (u8)b; sa[6] = (u8)c; sa[7] = (u8)d;
    for(int i = 8; i < 16; i++) sa[i] = 0;
}
u64 entry_rsp;
__asm__(".globl _start\n_start:\n mov %rsp, entry_rsp(%rip)\n sub $8, %rsp\n jmp go\n");
void go(void){
    if((entry_rsp & 15) != 0) sys1(60, 11);
    out(startmsg, sizeof(startmsg) - 1);
    static u64 ts1[2], ts2[2], tv[2];
    if(sys3(228, 0, (i64)ts1, 0)) sys1(60, 12);
    if(ts1[0] < 1700000000ULL) sys1(60, 12);
    if(sys3(96, (i64)tv, 0, 0)) sys1(60, 12);
    if(tv[0] + 2 < ts1[0] || ts1[0] + 2 < tv[0]) sys1(60, 12);
    if(sys3(228, 1, (i64)ts1, 0)) sys1(60, 12);
    static u64 req[2]; req[0] = 0; req[1] = 150000000ULL;
    if(sys3(35, (i64)req, 0, 0)) sys1(60, 13);
    if(sys3(228, 1, (i64)ts2, 0)) sys1(60, 13);
    { i64 dms = (i64)(ts2[0] - ts1[0]) * 1000 + (i64)(ts2[1] - ts1[1]) / 1000000;
      if(dms < 100 || dms > 5000) sys1(60, 13); }
    static char cwd[128];
    if(sys3(79, (i64)cwd, 128, 0) != 2) sys1(60, 14);
    if(!(cwd[0] == '/' && cwd[1] == 0)) sys1(60, 14);
    /* signals: install a dummy handler for SIGTERM, read it back */
    static u64 act[4], oact[4];
    act[0] = 0x401234; act[1] = 0; act[2] = 0; act[3] = 0;
    if(sys6(13, 15, (i64)act, (i64)oact, 8, 0, 0)) sys1(60, 16);
    act[0] = 0;
    if(sys6(13, 15, 0, (i64)oact, 8, 0, 0)) sys1(60, 16);
    if(oact[0] != 0x401234) sys1(60, 16);
    static u64 setv[1], oset[1]; setv[0] = 1ULL << 14;
    if(sys6(14, 0, (i64)setv, (i64)oset, 8, 0, 0)) sys1(60, 16);
    oset[0] = 0;
    if(sys6(14, 0, 0, (i64)oset, 8, 0, 0)) sys1(60, 16);
    if(!(oset[0] & (1ULL << 14))) sys1(60, 16);
    i64 pid = sys1(39, 0);
    if(sys3(62, pid, 0, 0)) sys1(60, 16);
    if(sys3(62, pid, 15, 0)) sys1(60, 16);              /* handler registered: must survive */
    /* pipe2 round trip + poll */
    static int fds[2];
    if(sys3(293, (i64)fds, 0, 0)) sys1(60, 15);
    struct pollfd p; p.fd = fds[0]; p.events = 1; p.revents = 0;
    if(sys3(7, (i64)&p, 1, 0) != 0) sys1(60, 15);
    if(sys3(1, fds[1], (i64)"PIP", 3) != 3) sys1(60, 15);
    p.revents = 0;
    if(sys3(7, (i64)&p, 1, 0) != 1) sys1(60, 15);
    char pb[4];
    if(sys3(0, fds[0], (i64)pb, 3) != 3) sys1(60, 15);
    if(!(pb[0] == 'P' && pb[1] == 'I' && pb[2] == 'P')) sys1(60, 15);
    /* TCP pair + getpeername */
    static u8 sa[16];
    i64 srv = sys3(41, 2, 1, 0); if(srv < 0) sys1(60, 17);
    mksa(sa, 0, 0, 0, 0, 5009);
    if(sys3(49, srv, (i64)sa, 16)) sys1(60, 17);
    if(sys3(50, srv, 4, 0)) sys1(60, 17);
    i64 cli = sys3(41, 2, 1, 0); if(cli < 0) sys1(60, 17);
    mksa(sa, 127, 0, 0, 1, 5009);
    if(sys3(42, cli, (i64)sa, 16)) sys1(60, 17);
    i64 acc = sys3(43, srv, 0, 0); if(acc < 0) sys1(60, 17);
    static u8 pa[16]; static u32 alen;
    alen = 16;
    if(sys3(52, cli, (i64)pa, (i64)&alen)) sys1(60, 17);
    if(!(pa[0] == 2 && pa[2] == (5009 >> 8) && pa[3] == (5009 & 0xFF) && pa[4] == 127 && pa[7] == 1)) sys1(60, 17);
    alen = 16;
    if(sys3(52, acc, (i64)pa, (i64)&alen)) sys1(60, 17);
    if(!(pa[4] == 127 && pa[7] == 1 && (pa[2] || pa[3]))) sys1(60, 17);   /* ephemeral peer port */
    /* FIONBIO -> nonblocking read on empty socket returns -11 */
    int one = 1;
    if(sys3(16, acc, 0x5421, (i64)&one)) sys1(60, 18);
    if(sys3(72, acc, 3, 0) != 0x800) sys1(60, 18);
    char ch;
    if(sys3(0, acc, (i64)&ch, 1) != -11) sys1(60, 18);
    /* affinity + sysinfo */
    static u8 mask[16];
    if(sys3(123, 0, 16, (i64)mask) < 0) sys1(60, 19);
    if(mask[0] != 1) sys1(60, 19);
    static u64 info[16];
    if(sys3(99, (i64)info, 0, 0)) sys1(60, 19);
    if(info[4] == 0) sys1(60, 19);
    out(okmsg, sizeof(okmsg) - 1);
    sys1(60, 0);
    for(;;){}
}
