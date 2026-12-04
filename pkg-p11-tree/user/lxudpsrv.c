/* O44 step 2 companion: in-guest UDP echo server for the o45 acceptance.
 * In this sandbox the host blocks all UDP sends (EPERM), so no host-side
 * UDP fixture can exist; the client instead targets the guest's own
 * slirp address (10.0.2.15), slirp reflects the frames back, and this
 * server — a second Linux process in the same guest — echoes them.
 * Spawned (not waited on) by the shell's `lxudpsrv` command. */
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
static void out(const char* s, u64 n){ sys3(1, 1, (i64)s, (i64)n); }
static const char ready[] = "LXSRV READY\n";
static void hexout(const u8* p, u64 n){
    static const char* H = "0123456789ABCDEF";
    char b[3]; b[2] = ' ';
    for(u64 i = 0; i < n; i++){ b[0] = H[p[i] >> 4]; b[1] = H[p[i] & 15]; out(b, 3); }
}
static const char echopfx[] = "ECHO ";
void _start(void){
    u8 sa[16];
    i64 s = sys3(41, 2, 2, 0);
    if(s < 0) sys3(60, 21, 0, 0);
    sa[0] = 2; sa[1] = 0; sa[2] = (7779 >> 8); sa[3] = (7779 & 0xFF);
    for(int i = 4; i < 16; i++) sa[i] = 0;
    if(sys3(49, s, (i64)sa, 16) != 0) sys3(60, 22, 0, 0);
    out(ready, sizeof(ready) - 1);
    static char buf[1472];
    for(;;){
        u8 from[16]; unsigned flen = 16;
        i64 n = sys6(45, s, (i64)buf, sizeof(buf), 0, (i64)from, (i64)&flen);
        if(n < 0) continue;                       /* timeout tick: keep serving */
        out(echopfx, sizeof(echopfx) - 1);
        out(buf, (u64)(n > 16 ? 16 : n));
        out("\n", 1);
        out("FROM ", 5); hexout(from, 8); out("\n", 1);
        i64 src_rc = sys6(44, s, (i64)buf, n, 0, (i64)from, 16);
        out(src_rc == n ? "SEND OK\n" : "SEND ERR\n", 9);
    }
}
