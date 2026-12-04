/* o222: guest driver for RX TCP checksum verification.
 * WIRE phase: connect to the harness's crafted-frame peer at
 * 10.9.9.1:8080 and read three messages in order. The peer sends
 * message 2 first with a corrupted checksum field and message 3
 * first with a corrupted payload (stale checksum); both must be
 * dropped by the kernel (serial BADCKSUM lines), and only the clean
 * retransmissions may arrive here. If a bad segment leaked through,
 * the byte stream would desync and the exact-match reads below fail.
 * LOOP phase: a 127.0.0.1 self-connection exchanges a token both
 * ways -- loopback delivery now passes through RX verification with
 * the sender's true pseudo-header, so this must NOT be dropped. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static int fails = 0;
#define T(name, cond) do { int _c = !!(cond); printf("P222 %s %s\n", name, _c ? "PASS" : "FAIL"); if (!_c) fails++; } while (0)

/* Read until `want` (NUL-terminated, no NUL on the wire) has been
 * consumed exactly, or timeout. Returns 1 on exact match. */
static int read_exact_str(int fd, const char *want){
    size_t wl = strlen(want), got = 0;
    char buf[64];
    /* This stack's recv returns 0 on its internal 3 s wait cap (not
     * just on EOF; SO_RCVTIMEO is not implemented), so a 0 is "no
     * data yet": keep waiting until the overall deadline. The peer
     * in this scenario never closes mid-phase, so EOF-vs-timeout
     * ambiguity cannot hide a real close here. */
    long deadline = (long)time(NULL) + 90;
    while(got < wl){
        ssize_t n = recv(fd, buf + got, wl - got, 0);
        if(n < 0){
            printf("P222 RECVFAIL n=%d errno=%d got=%u want=%s\n",
                   (int)n, errno, (unsigned)got, want);
            return 0;
        }
        if(n == 0){
            if((long)time(NULL) >= deadline){
                printf("P222 RECVFAIL timeout got=%u want=%s\n",
                       (unsigned)got, want);
                return 0;
            }
            continue;
        }
        got += (size_t)n;
    }
    buf[got] = 0;
    if(strcmp(buf, want) != 0)
        printf("P222 MISMATCH got=[%s] want=[%s]\n", buf, want);
    return strcmp(buf, want) == 0;
}

static void set_timeouts(int fd, int sec){
    struct timeval tv; tv.tv_sec = sec; tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

int main(void){
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("P222 START\n");

    /* ---- WIRE ---- */
    int w = socket(AF_INET, SOCK_STREAM, 0);
    T("WIRE_SOCK", w >= 0);
    if(w >= 0){
        set_timeouts(w, 60);
        struct sockaddr_in a; memset(&a, 0, sizeof a);
        a.sin_family = AF_INET; a.sin_port = htons(8080);
        a.sin_addr.s_addr = inet_addr("10.9.9.1");
        int rc = connect(w, (struct sockaddr *)&a, sizeof a);
        T("WIRE_CONNECT", rc == 0);
        if(rc == 0){
            T("WIRE1", read_exact_str(w, "GOOD-ONE\n"));
            T("WIRE2", read_exact_str(w, "GOOD-TWO\n"));
            T("WIRE3", read_exact_str(w, "GOOD-THREE\n"));
        }
        close(w);
    }

    /* ---- LOOP ---- */
    int ls = socket(AF_INET, SOCK_STREAM, 0);
    T("LOOP_SOCK", ls >= 0);
    if(ls >= 0){
        set_timeouts(ls, 30);
        int one = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        struct sockaddr_in la; memset(&la, 0, sizeof la);
        la.sin_family = AF_INET; la.sin_port = htons(18080);
        la.sin_addr.s_addr = inet_addr("127.0.0.1");
        int ok = bind(ls, (struct sockaddr *)&la, sizeof la) == 0 && listen(ls, 4) == 0;
        T("LOOP_LISTEN", ok);
        if(ok){
            int c = socket(AF_INET, SOCK_STREAM, 0);
            set_timeouts(c, 30);
            int rc = connect(c, (struct sockaddr *)&la, sizeof la);
            T("LOOP_CONNECT", rc == 0);
            if(rc == 0){
                int s = accept(ls, NULL, NULL);
                T("LOOP_ACCEPT", s >= 0);
                if(s >= 0){
                    set_timeouts(s, 30);
                    T("LOOP_SEND", send(c, "LOOP-PING", 9, 0) == 9);
                    T("LOOP_RECV", read_exact_str(s, "LOOP-PING"));
                    T("LOOP_REPLY", send(s, "LOOP-PONG", 9, 0) == 9);
                    T("LOOP_ECHO", read_exact_str(c, "LOOP-PONG"));
                    close(s);
                }
            }
            if(c >= 0) close(c);
        }
        close(ls);
    }

    printf("P222 DONE fails=%d\n", fails);
    return fails ? 1 : 0;
}
