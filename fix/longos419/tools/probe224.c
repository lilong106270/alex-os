/* o224: guest driver for RX IP-header + UDP checksum verification.
 * WIRE phase: bind UDP 9090, send READY to the harness's crafted-
 * frame peer at 10.9.9.1:9091, then receive a scripted sequence.
 * The peer interleaves bad datagrams that the kernel must drop:
 *   "U-ONE"       good IP cksum, good UDP cksum        -> arrives
 *   "U-TWO-BAD"   good IP cksum, UDP field corrupted   -> dropped
 *   "U-TWO"       clean retransmit                     -> arrives
 *   "U-THREE-BADIP" IP header cksum corrupted          -> dropped
 *   "U-THREE"     clean retransmit                     -> arrives
 *   "U-FOUR-ZERO" UDP checksum field 0 (not computed)  -> arrives
 *   "U-FIVE-BADP" payload flipped after UDP cksum      -> dropped
 *   "U-FIVE"      clean retransmit                     -> arrives
 * Exact-sequence matching proves no bad datagram leaked: a leak
 * would surface as the wrong payload at some step.
 * LOOP phase: a 127.0.0.1 UDP self-exchange proves loopback
 * delivery is not falsely dropped (loopback bypasses the wire
 * verification point, and this stack's UDP sender writes checksum
 * 0 anyway -- both by construction). */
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
#define T(name, cond) do { int _c = !!(cond); printf("P224 %s %s\n", name, _c ? "PASS" : "FAIL"); if (!_c) fails++; } while (0)

/* Receive one datagram and require an exact payload match, waiting
 * up to `secs`. recv on this stack may return early (internal wait
 * caps, SO_RCVTIMEO not implemented), so loop until the deadline. */
static int recv_expect(int fd, const char *want, int secs){
    char buf[256];
    long deadline = (long)time(NULL) + secs;
    for(;;){
        struct sockaddr_in from; socklen_t fl = sizeof from;
        ssize_t n = recvfrom(fd, buf, sizeof buf - 1, 0,
                             (struct sockaddr *)&from, &fl);
        if(n > 0){
            buf[n] = 0;
            if(strcmp(buf, want) != 0)
                printf("P224 MISMATCH got=[%s] want=[%s]\n", buf, want);
            return strcmp(buf, want) == 0;
        }
        if((long)time(NULL) >= deadline){
            printf("P224 RECVFAIL timeout want=[%s] n=%d errno=%d\n",
                   want, (int)n, errno);
            return 0;
        }
    }
}

int main(void){
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("P224 START\n");

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    T("WIRE_SOCK", s >= 0);
    if(s < 0){ printf("P224 DONE fails=%d\n", fails); return 1; }
    struct timeval tv; tv.tv_sec = 5; tv.tv_usec = 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

    struct sockaddr_in me; memset(&me, 0, sizeof me);
    me.sin_family = AF_INET; me.sin_port = htons(9090);
    me.sin_addr.s_addr = INADDR_ANY;
    int rc = bind(s, (struct sockaddr *)&me, sizeof me);
    T("WIRE_BIND", rc == 0);

    struct sockaddr_in peer; memset(&peer, 0, sizeof peer);
    peer.sin_family = AF_INET; peer.sin_port = htons(9091);
    peer.sin_addr.s_addr = inet_addr("10.9.9.1");
    ssize_t sn = sendto(s, "READY", 5, 0, (struct sockaddr *)&peer, sizeof peer);
    T("WIRE_READY", sn == 5);

    T("RECV_ONE",   recv_expect(s, "U-ONE", 90));
    T("RECV_TWO",   recv_expect(s, "U-TWO", 90));
    T("RECV_THREE", recv_expect(s, "U-THREE", 90));
    T("RECV_ZERO",  recv_expect(s, "U-FOUR-ZERO", 90));
    T("RECV_FIVE",  recv_expect(s, "U-FIVE", 90));
    close(s);

    /* ---- LOOP: 127.0.0.1 UDP self-exchange ---- */
    int rx = socket(AF_INET, SOCK_DGRAM, 0);
    int tx = socket(AF_INET, SOCK_DGRAM, 0);
    T("LOOP_SOCK", rx >= 0 && tx >= 0);
    int lok = 0;
    if(rx >= 0 && tx >= 0){
        setsockopt(rx, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        struct sockaddr_in la; memset(&la, 0, sizeof la);
        la.sin_family = AF_INET; la.sin_port = htons(9092);
        la.sin_addr.s_addr = inet_addr("127.0.0.1");
        if(bind(rx, (struct sockaddr *)&la, sizeof la) == 0){
            ssize_t n = sendto(tx, "LOOP-TOKEN", 10, 0,
                               (struct sockaddr *)&la, sizeof la);
            if(n == 10) lok = recv_expect(rx, "LOOP-TOKEN", 30);
        }
    }
    T("LOOP", lok);
    if(rx >= 0) close(rx);
    if(tx >= 0) close(tx);

    printf("P224 DONE fails=%d\n", fails);
    return fails != 0;
}
