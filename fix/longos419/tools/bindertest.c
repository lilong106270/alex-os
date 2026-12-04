/* A-8 stage 1 probe: raw /dev/binder protocol over the lx layer.
   Parent = client, forked child = context manager (handle 0).
   One synchronous transaction: "PING-1234" (code 7) -> "PONG-5678". */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>

#define BINDER_WRITE_READ 0xC0306201
#define BINDER_SET_MAX_THREADS 0x40046205
#define BINDER_SET_CONTEXT_MGR 0x6207
#define BINDER_VERSION_REQ 0xC0046209

#define BC_TRANSACTION 0x40406300u
#define BC_REPLY 0x40406301u
#define BC_FREE_BUFFER 0x40086303u
#define BC_ENTER_LOOPER 0x630Cu
#define BR_TRANSACTION 0x80407202u
#define BR_REPLY 0x80407203u
#define BR_DEAD_REPLY 0x7205u
#define BR_TRANSACTION_COMPLETE 0x7206u
#define BR_FAILED_REPLY 0x7211u

struct btxn {
    uint64_t target; uint64_t cookie;
    uint32_t code; uint32_t flags;
    int32_t spid; uint32_t seuid;
    uint64_t dsz; uint64_t osz;
    uint64_t buffer; uint64_t offsets;
};
struct bwr { uint64_t wsz, wcons, wbuf, rsz, rcons, rbuf; };

static int bfd;

static int transact(int code, const char *data, int len, char *reply_out, int *reply_len) {
    uint8_t ws[4 + 64]; uint8_t rs[4096];
    *(uint32_t *)ws = BC_TRANSACTION;
    struct btxn *t = (struct btxn *)(ws + 4);
    memset(t, 0, 64);
    t->target = 0; t->code = code; t->dsz = len;
    t->buffer = (uint64_t)(uintptr_t)data;
    struct bwr b = { .wsz = sizeof ws, .wbuf = (uint64_t)(uintptr_t)ws,
                     .rsz = sizeof rs, .rbuf = (uint64_t)(uintptr_t)rs };
    if (ioctl(bfd, BINDER_WRITE_READ, &b) < 0) return -errno;
    uint64_t off = 0, end = b.rcons;
    while (off + 4 <= end) {
        uint32_t cmd = *(uint32_t *)(rs + off);
        if (cmd == BR_TRANSACTION_COMPLETE) { off += 4; continue; }
        if (cmd == BR_FAILED_REPLY) return -1001;
        if (cmd == BR_DEAD_REPLY) return -1002;
        if (cmd == BR_REPLY) {
            struct btxn *rt = (struct btxn *)(rs + off + 4);
            memcpy(reply_out, (void *)(uintptr_t)rt->buffer, rt->dsz);
            *reply_len = (int)rt->dsz;
            uint8_t fs[12];
            *(uint32_t *)fs = BC_FREE_BUFFER;
            *(uint64_t *)(fs + 4) = rt->buffer;
            struct bwr fb = { .wsz = 12, .wbuf = (uint64_t)(uintptr_t)fs };
            ioctl(bfd, BINDER_WRITE_READ, &fb);
            return 0;
        }
        off += 4;   /* BR_OK / BR_NOOP / anything small: skip */
    }
    return -1004;
}

static int serve_once(void) {
    uint8_t rs[4096];
    uint32_t enter = BC_ENTER_LOOPER;
    struct bwr b = { .wsz = 4, .wbuf = (uint64_t)(uintptr_t)&enter,
                     .rsz = sizeof rs, .rbuf = (uint64_t)(uintptr_t)rs };
    if (ioctl(bfd, BINDER_WRITE_READ, &b) < 0) return -errno;
    uint64_t off = 0, end = b.rcons;
    while (off + 4 <= end) {
        uint32_t cmd = *(uint32_t *)(rs + off);
        if (cmd == BR_TRANSACTION) {
            struct btxn *t = (struct btxn *)(rs + off + 4);
            char payload[64];
            int plen = t->dsz < 63 ? (int)t->dsz : 63;
            memcpy(payload, (void *)(uintptr_t)t->buffer, plen);
            payload[plen] = 0;
            printf("MGR-GOT code=%u data=%s\n", t->code, payload);
            fflush(stdout);
            static const char pong[] = "PONG-5678";
            uint8_t ws[4 + 64 + 4 + 8];
            *(uint32_t *)ws = BC_REPLY;
            struct btxn *rt = (struct btxn *)(ws + 4);
            memset(rt, 0, 64);
            rt->dsz = 9;
            rt->buffer = (uint64_t)(uintptr_t)pong;
            *(uint32_t *)(ws + 68) = BC_FREE_BUFFER;
            *(uint64_t *)(ws + 72) = t->buffer;
            struct bwr rb = { .wsz = sizeof ws, .wbuf = (uint64_t)(uintptr_t)ws };
            if (ioctl(bfd, BINDER_WRITE_READ, &rb) < 0) return -errno;
            return 0;
        }
        off += 4;
    }
    return -2000;
}

int main(void) {
    bfd = open("/dev/binder", O_RDWR);
    if (bfd < 0) { printf("BINDER-OPEN-FAIL %d\n", errno); return 1; }
    struct { int32_t v; } ver = { 0 };
    if (ioctl(bfd, BINDER_VERSION_REQ, &ver) < 0 || ver.v != 8) {
        printf("BINDER-VER-FAIL\n"); return 1;
    }
    printf("BINDER-VER-OK\n");
    uint32_t mt = 1;
    ioctl(bfd, BINDER_SET_MAX_THREADS, &mt);
    void *buf = mmap(NULL, 128 * 1024, PROT_READ, MAP_PRIVATE, bfd, 0);
    if (buf == MAP_FAILED) { printf("BINDER-MAP-FAIL %d\n", errno); return 1; }
    printf("BINDER-MAP-OK\n");
    fflush(stdout);
    pid_t kid = fork();
    if (kid == 0) {
        if (ioctl(bfd, BINDER_SET_CONTEXT_MGR, 0) < 0) {
            printf("MGR-SETCM-FAIL %d\n", errno);
            _exit(2);
        }
        printf("MGR-READY\n");
        fflush(stdout);
        int rc = serve_once();
        printf("MGR-SERVED rc=%d\n", rc);
        fflush(stdout);
        _exit(rc ? 3 : 0);
    }
    char rep[64]; int rlen = 0, rc = -1;
    for (int i = 0; i < 60 && rc; i++) {
        rc = transact(7, "PING-1234", 9, rep, &rlen);
        if (rc) for (int j = 0; j < 2000; j++) sched_yield();
    }
    if (rc) { printf("BINDER-CLIENT-FAIL rc=%d\n", rc); return 1; }
    rep[rlen] = 0;
    printf("CLIENT-REPLY len=%d data=%s\n", rlen, rep);
    if (rlen == 9 && !memcmp(rep, "PONG-5678", 9)) printf("BINDER-PONG-OK\n");
    int st;
    waitpid(kid, &st, 0);
    if (WIFEXITED(st) && WEXITSTATUS(st) == 0) printf("BINDER-ALL-OK\n");
    fflush(stdout);
    return 0;
}
