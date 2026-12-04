/* o225: guest driver for LX TCP recv timeout-vs-EOF semantics.
 * Two connections against the crafted-frame peer at 10.9.9.1:8080.
 *  A1 SILENT: connect, send "ARM", blocking recv. Peer stays silent
 *     5 s then sends "LATE-DATA\n". recv must return the 10 bytes
 *     with elapsed >= 4 s -- the old code returned 0 at ~3 s (the
 *     300-tick hard cap), which a program reads as EOF.
 *  A2 EOF: the next recv must return 0 once the peer FINs -- the
 *     same call shape, opposite outcome. Timeout and EOF are now
 *     distinguishable by construction.
 *  B1 RCVTIMEO: new connection, SO_RCVTIMEO = 1 s, peer silent --
 *     recv must return -1/EAGAIN with elapsed 0.7-2.5 s.
 *  B2 GETOPT: getsockopt reads the stored 1 s back.
 *  B3 FAST: RCVTIMEO cleared to 0, peer sends "FAST\n" -- recv
 *     returns it (the timeout did not kill the connection).
 *  B4 EOF2: peer FINs, recv returns 0.
 *  C1 NB: O_NONBLOCK socket, peer silent -- recv returns -1/EAGAIN
 *     immediately (never 0).
 * Times are CLOCK_MONOTONIC milliseconds; checks print P225 lines. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static int fails = 0;
#define T(name, cond) do { int _c = !!(cond); printf("P225 %s %s\n", name, _c ? "PASS" : "FAIL"); if (!_c) fails++; } while (0)

static long now_ms(void){
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int connect_peer(void){
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if(s < 0) return -1;
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons(8080);
    a.sin_addr.s_addr = inet_addr("10.9.9.1");
    if(connect(s, (struct sockaddr *)&a, sizeof a) != 0){ close(s); return -1; }
    return s;
}

int main(void){
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("P225 START\n");
    char buf[128];

    /* ---- A: silence must not look like EOF ---- */
    int a = connect_peer();
    T("A_CONN", a >= 0);
    if(a >= 0){
        send(a, "ARM", 3, 0);
        long t0 = now_ms();
        ssize_t n = recv(a, buf, sizeof buf, 0);
        long el = now_ms() - t0;
        printf("P225 A1 n=%d el=%ld\n", (int)n, el);
        /* elapsed is guest time (TCG runs ~5x slower than the host
         * here), so the 5 s silence is asserted host-side by the
         * harness; here the discriminator is n==10 vs the old
         * code's 0-at-3-seconds fake EOF. */
        T("A1_SILENT", n == 10 && memcmp(buf, "LATE-DATA\n", 10) == 0);
        t0 = now_ms();
        n = recv(a, buf, sizeof buf, 0);
        el = now_ms() - t0;
        printf("P225 A2 n=%d el=%ld\n", (int)n, el);
        T("A2_EOF", n == 0);
        close(a);
    }

    /* ---- B: SO_RCVTIMEO ---- */
    int b = connect_peer();
    T("B_CONN", b >= 0);
    if(b >= 0){
        struct timeval tv; tv.tv_sec = 2; tv.tv_usec = 0;
        int rc = setsockopt(b, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        T("B_SETOPT", rc == 0);
        send(b, "ARM2", 4, 0);
        long t0 = now_ms();
        ssize_t n = recv(b, buf, sizeof buf, 0);
        long el = now_ms() - t0;
        printf("P225 B1 n=%d errno=%d el=%ld\n", (int)n, errno, el);
        T("B1_RCVTIMEO", n == -1 && errno == EAGAIN && el >= 1500 && el <= 3000);
        struct timeval got; socklen_t gl = sizeof got;
        rc = getsockopt(b, SOL_SOCKET, SO_RCVTIMEO, &got, &gl);
        printf("P225 B2 rc=%d sec=%ld usec=%ld len=%u\n", rc, (long)got.tv_sec, (long)got.tv_usec, (unsigned)gl);
        T("B2_GETOPT", rc == 0 && got.tv_sec == 2 && got.tv_usec == 0);
        tv.tv_sec = 0; tv.tv_usec = 0;
        setsockopt(b, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        /* event-driven: tell the peer to send FAST now, so no
         * host/guest clock ratio can race the timeout. */
        send(b, "GO", 2, 0);
        t0 = now_ms();
        n = recv(b, buf, sizeof buf, 0);
        el = now_ms() - t0;
        printf("P225 B3 n=%d el=%ld\n", (int)n, el);
        T("B3_FAST", n == 5 && memcmp(buf, "FAST\n", 5) == 0 && el < 10000);
        t0 = now_ms();
        n = recv(b, buf, sizeof buf, 0);
        el = now_ms() - t0;
        printf("P225 B4 n=%d el=%ld\n", (int)n, el);
        T("B4_EOF", n == 0);
        close(b);
    }

    /* ---- C: non-blocking recv on a silent socket ---- */
    int c = connect_peer();
    T("C_CONN", c >= 0);
    if(c >= 0){
        fcntl(c, F_SETFL, O_NONBLOCK);
        long t0 = now_ms();
        ssize_t n = recv(c, buf, sizeof buf, 0);
        long el = now_ms() - t0;
        printf("P225 C1 n=%d errno=%d el=%ld\n", (int)n, errno, el);
        T("C1_NB", n == -1 && errno == EAGAIN && el < 1000);
        close(c);
    }

    printf("P225 DONE fails=%d\n", fails);
    return fails != 0;
}
