/* O46: Linux-ABI TCP server test, single process over loopback.
 * listen on 127.0.0.1:5007; twice: connect a client, accept it (peer
 * address verified), exchange a request/response pair in both
 * directions, close. Freestanding raw syscalls, -mno-sse like lxsock.
 * Exit codes: 11 socket, 12 bind, 13 listen, 14 connect, 15 accept,
 * 16 client->server data, 17 server->client data, 18 peer addr. */
typedef unsigned long u64;
typedef long i64;
typedef unsigned char u8;
static i64 sys3(i64 n, i64 a, i64 b, i64 c){
    i64 r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
    return r;
}
static i64 sys1(i64 n, i64 a){ return sys3(n, a, 0, 0); }
static void out(const char* s, u64 n){ sys3(1, 1, (i64)s, (i64)n); }
static int eq(const char* a, const char* b, u64 n){ for(u64 i = 0; i < n; i++) if(a[i] != b[i]) return 0; return 1; }
static void mksa(u8* sa, unsigned a, unsigned b, unsigned c, unsigned d, unsigned port){
    sa[0] = 2; sa[1] = 0;
    sa[2] = (u8)(port >> 8); sa[3] = (u8)(port & 0xFF);
    sa[4] = (u8)a; sa[5] = (u8)b; sa[6] = (u8)c; sa[7] = (u8)d;
    for(int i = 8; i < 16; i++) sa[i] = 0;
}
static int readn(i64 fd, char* buf, int want){
    int got = 0;
    while(got < want){
        i64 n = sys3(0, fd, (i64)(buf + got), want - got);
        if(n <= 0) return -1;
        got += (int)n;
    }
    return got;
}
static const char startmsg[] = "LXSRV START\n";
static const char okmsg[]    = "LXSRV OK\n";
static const char req1[] = "PING"; static const char resp1[] = "PONG";
static const char req2[] = "PIN2"; static const char resp2[] = "PON2";
static void cycle(i64 srv, const char* req, const char* resp){
    u8 sa[16]; static u8 peer[16]; unsigned plen = 16; char buf[8];
    i64 cli = sys3(41, 2, 1, 0);
    if(cli < 0) sys1(60, 11);
    mksa(sa, 127, 0, 0, 1, 5007);
    if(sys3(42, cli, (i64)sa, 16) != 0) sys1(60, 14);
    i64 acc = sys3(43, srv, (i64)peer, (i64)&plen);
    if(acc < 0) sys1(60, 15);
    if(!(peer[0] == 2 && peer[4] == 127 && peer[5] == 0 && peer[6] == 0 && peer[7] == 1)) sys1(60, 18);
    if(sys3(1, cli, (i64)req, 4) != 4) sys1(60, 16);
    if(readn(acc, buf, 4) != 4 || !eq(buf, req, 4)) sys1(60, 16);
    if(sys3(1, acc, (i64)resp, 4) != 4) sys1(60, 17);
    if(readn(cli, buf, 4) != 4 || !eq(buf, resp, 4)) sys1(60, 17);
    sys1(3, acc); sys1(3, cli);
}
void _start(void){
    out(startmsg, sizeof(startmsg) - 1);
    u8 sa[16];
    i64 srv = sys3(41, 2, 1, 0);
    if(srv < 0) sys1(60, 11);
    mksa(sa, 0, 0, 0, 0, 5007);
    if(sys3(49, srv, (i64)sa, 16) != 0) sys1(60, 12);
    if(sys3(50, srv, 4, 0) != 0) sys1(60, 13);
    cycle(srv, req1, resp1);
    cycle(srv, req2, resp2);
    sys1(3, srv);
    out(okmsg, sizeof(okmsg) - 1);
    sys1(60, 0);
    for(;;){}
}
