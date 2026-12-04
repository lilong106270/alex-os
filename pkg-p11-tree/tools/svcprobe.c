/* A-8 stage 2 probe: register a hand-rolled service with the REAL
   servicemanager (ADD_SERVICE with an embedded flat_binder_object),
   serve a call on it, and call it back through CHECK_SERVICE.

   svcprobe server: ADD_SERVICE "alex.test" (object ptr 0xA5A50001,
     cookie 0xC00C0002) -> prints SVC-REG-OK; then loopers: a call with
     code 42 and the right cookie is answered with int32 0 + int32 777
     and prints SVC-SERVED.
   svcprobe client: CHECK_SERVICE "alex.test" -> extracts the handle
     the kernel minted for us -> prints SVC-HANDLE-OK; calls code 42 on
     it -> expects 777 -> prints SVC-PONG-777. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

#define BINDER_WRITE_READ 0xC0306201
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

#define T_BINDER 0x73622a85u
#define T_HANDLE 0x73682a85u

#define OBJ_PTR 0xA5A50001ULL
#define OBJ_COOKIE 0xC00C0002ULL

struct btxn {
    uint64_t target; uint64_t cookie;
    uint32_t code; uint32_t flags;
    int32_t spid; uint32_t seuid;
    uint64_t dsz; uint64_t osz;
    uint64_t buffer; uint64_t offsets;
};
struct bwr { uint64_t wsz, wcons, wbuf, rsz, rcons, rbuf; };

static int bfd;

/* --- parcel builder --- */
static uint8_t pbuf[1024]; static int plen;
static uint64_t poffs[8]; static int pnoff;
static void p_reset(void) { plen = 0; pnoff = 0; }
static void p_raw(const void *d, int n) { memcpy(pbuf + plen, d, n); plen += n; }
static void p_i32(int32_t v) { p_raw(&v, 4); }
static void p_s16(const char *s) {
    int n = (int)strlen(s);
    p_i32(n);
    for (int i = 0; i < n; i++) { uint16_t c = (uint8_t)s[i]; p_raw(&c, 2); }
    uint16_t z = 0; p_raw(&z, 2);
    while (plen & 3) { uint8_t b = 0; p_raw(&b, 1); }
}
static void p_token(void) { p_i32(0); p_i32(-1); p_i32(0x53595354); p_s16("android.os.IServiceManager"); }   /* strict mode, work source, 'SYST' header (all mandatory in this libbinder's Parcel::writeInterfaceToken), descriptor */
static void p_binder(uint64_t ptr, uint64_t cookie) {
    poffs[pnoff++] = (uint64_t)plen;
    uint32_t hdr[2] = { T_BINDER, 0x7f };
    p_raw(hdr, 8); p_raw(&ptr, 8); p_raw(&cookie, 8);
}

/* synchronous call; on success fills rdata/rlen/roffs/rn_off (pointing
   into the mmap'd receive buffer, valid until free_reply()) */
static uint8_t rstore[8192];
static uint64_t rostore[8];
static int transact(uint64_t target, int code, int oneway,
                    uint8_t **rdata, uint64_t *rlen, uint64_t **roffs, uint64_t *rnoff) {
    uint8_t ws[4 + 64]; uint8_t rs[8192];
    *(uint32_t *)ws = BC_TRANSACTION;
    struct btxn *t = (struct btxn *)(ws + 4);
    memset(t, 0, 64);
    t->target = target; t->code = code; t->flags = oneway ? 1 : 0;
    t->dsz = plen; t->osz = pnoff * 8;
    t->buffer = (uint64_t)(uintptr_t)pbuf;
    t->offsets = (uint64_t)(uintptr_t)poffs;
    struct bwr b = { .wsz = sizeof ws, .wbuf = (uint64_t)(uintptr_t)ws,
                     .rsz = sizeof rs, .rbuf = (uint64_t)(uintptr_t)rs };
    if (ioctl(bfd, BINDER_WRITE_READ, &b) < 0) return -errno;
    uint64_t off = 0, end = b.rcons;
    int spins = 0;
    for (;;) {
    while (off + 4 <= end) {
        uint32_t cmd = *(uint32_t *)(rs + off);
        if (cmd == BR_TRANSACTION_COMPLETE) { off += 4; if (oneway) return 0; continue; }
        if (cmd == BR_FAILED_REPLY) return -1001;
        if (cmd == BR_DEAD_REPLY) return -1002;
        if (cmd == BR_REPLY) {
            struct btxn *rt = (struct btxn *)(rs + off + 4);
            memcpy(rstore, (void *)(uintptr_t)rt->buffer, rt->dsz);
            *rdata = rstore; *rlen = rt->dsz;
            *rnoff = rt->osz / 8;
            if (*rnoff > 8) *rnoff = 8;
            for (uint64_t q = 0; q < *rnoff; q++)
                rostore[q] = ((uint64_t *)(uintptr_t)rt->offsets)[q];
            *roffs = rostore;
            uint8_t fs[12];
            *(uint32_t *)fs = BC_FREE_BUFFER;
            *(uint64_t *)(fs + 4) = rt->buffer;
            struct bwr fb = { .wsz = 12, .wbuf = (uint64_t)(uintptr_t)fs };
            ioctl(bfd, BINDER_WRITE_READ, &fb);
            return 0;
        }
        off += 4;
    }
    /* only TRANSACTION_COMPLETE (or nothing) so far: a synchronous call
       must re-issue WRITE_READ to collect the pending BR_REPLY - that is
       what IPCThreadState does on real binder */
    if (oneway || spins++ > 500) return -1004;
    memset(&b, 0, sizeof b);
    b.rsz = sizeof rs; b.rbuf = (uint64_t)(uintptr_t)rs;
    if (ioctl(bfd, BINDER_WRITE_READ, &b) < 0) return -errno;
    off = 0; end = b.rcons;
    }
}

static int open_binder(void) {
    bfd = open("/dev/binder", O_RDWR);
    if (bfd < 0) { printf("SVC-OPEN-FAIL %d\n", errno); return 1; }
    void *buf = mmap(NULL, 128 * 1024, PROT_READ, MAP_PRIVATE, bfd, 0);
    if (buf == MAP_FAILED) { printf("SVC-MAP-FAIL %d\n", errno); return 1; }
    return 0;
}

static int do_server(void) {
    if (open_binder()) return 1;
    /* ADD_SERVICE (code 3): token, String16 name, strong binder,
       stability trailer (int32, kLocal=3 - libbinder's flatten_binder
       appends it after every object and finishUnflattenBinder REQUIRES
       a known value; without it readStrongBinder fails and the stub
       replies header-only 0x80000001), allowIsolated (bool),
       dumpPriority (int32) */
    p_reset(); p_token(); p_s16("alex.test"); p_binder(OBJ_PTR, OBJ_COOKIE);
    p_i32(3); p_i32(0); p_i32(0);
    uint8_t *rd; uint64_t rl, *ro, rno;
    int rc = transact(0, 3, 0, &rd, &rl, &ro, &rno);
    if (rc || rl < 4 || *(int32_t *)rd != 0) { printf("SVC-REG-FAIL rc=%d rl=%llu w0=%08x\n", rc, (unsigned long long)rl, rl >= 4 ? *(uint32_t *)rd : 0); fflush(stdout); /* DIAGNOSTIC: stay alive so the real client can independently judge whether registration happened */ }
    else printf("SVC-REG-OK\n"); fflush(stdout);
    /* looper: answer code 42 with (0, 777), checking target + cookie */
    uint32_t enter = BC_ENTER_LOOPER;
    uint8_t rs[8192];
    struct bwr b = { .wsz = 4, .wbuf = (uint64_t)(uintptr_t)&enter,
                     .rsz = sizeof rs, .rbuf = (uint64_t)(uintptr_t)rs };
    for (;;) {
        if (ioctl(bfd, BINDER_WRITE_READ, &b) < 0) { printf("SVC-LOOP-FAIL %d\n", errno); return 1; }
        uint64_t off = 0, end = b.rcons;
        while (off + 4 <= end) {
            uint32_t cmd = *(uint32_t *)(rs + off);
            if (cmd == BR_TRANSACTION) {
                struct btxn *t = (struct btxn *)(rs + off + 4);
                if (t->code == 42 && t->cookie == OBJ_COOKIE && t->target == OBJ_PTR) {
                    uint8_t ws[4 + 64 + 12];
                    *(uint32_t *)ws = BC_REPLY;
                    struct btxn *rt = (struct btxn *)(ws + 4);
                    memset(rt, 0, 64);
                    static const int32_t ans[2] = { 0, 777 };
                    rt->dsz = 8; rt->buffer = (uint64_t)(uintptr_t)ans;
                    *(uint32_t *)(ws + 68) = BC_FREE_BUFFER;
                    *(uint64_t *)(ws + 72) = t->buffer;
                    struct bwr rb = { .wsz = sizeof ws, .wbuf = (uint64_t)(uintptr_t)ws };
                    ioctl(bfd, BINDER_WRITE_READ, &rb);
                    printf("SVC-SERVED\n"); fflush(stdout);
                } else {
                    printf("SVC-BADTXN code=%u tgt=%llx cookie=%llx\n", t->code,
                           (unsigned long long)t->target, (unsigned long long)t->cookie);
                    fflush(stdout);
                    /* still must free the buffer or the driver wedges */
                    uint8_t fs[12];
                    *(uint32_t *)fs = BC_FREE_BUFFER;
                    *(uint64_t *)(fs + 4) = t->buffer;
                    struct bwr fb = { .wsz = 12, .wbuf = (uint64_t)(uintptr_t)fs };
                    ioctl(bfd, BINDER_WRITE_READ, &fb);
                }
                off += 68; continue;
            }
            off += 4;
        }
        b.wsz = 0; b.wbuf = 0;   /* subsequent reads: pure blocking read */
    }
}

static int do_client(void) {
    if (open_binder()) return 1;
    /* CHECK_SERVICE (code 2): token, String16 name */
    p_reset(); p_token(); p_s16("alex.test");
    uint8_t *rd; uint64_t rl, *ro, rno;
    int rc = transact(0, 2, 0, &rd, &rl, &ro, &rno);
    if (rc || rl < 4 || *(int32_t *)rd != 0) { printf("SVC-CHECK-FAIL rc=%d\n", rc); return 1; }
    uint32_t handle = 0;
    for (uint64_t i = 0; i < rno; i++) {
        uint64_t o = ro[i];
        if (*(uint32_t *)(rd + o) == T_HANDLE) handle = *(uint32_t *)(rd + o + 8);
    }
    if (!handle) { printf("SVC-NOHANDLE\n"); return 1; }
    printf("SVC-HANDLE-OK h=%u\n", handle); fflush(stdout);
    /* call code 42 on the service object */
    p_reset(); p_i32(0);
    rc = transact(handle, 42, 0, &rd, &rl, &ro, &rno);
    if (rc || rl < 8 || *(int32_t *)rd != 0) { printf("SVC-CALL-FAIL rc=%d\n", rc); return 1; }
    int32_t v = *(int32_t *)(rd + 4);
    printf("SVC-REPLY-V %d\n", v);
    if (v == 777) printf("SVC-PONG-777\n");
    fflush(stdout);
    return v == 777 ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "server")) return do_server();
    if (argc > 1 && !strcmp(argv[1], "client")) return do_client();
    printf("usage: svcprobe server|client\n");
    return 2;
}
