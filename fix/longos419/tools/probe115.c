/* o104 probe 6: credential syscalls — setreuid/setregid/setresuid/setresgid,
 * getresuid/getresgid, seteuid/setegid library paths, EPERM rules, fork
 * inheritance, /proc/self/status Uid/Gid lines. Identity bookkeeping only. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/wait.h>

static int fails = 0;
static void chk(const char *name, int good) {
    printf("P115 %s %s\n", name, good ? "OK" : "BAD");
    if (!good) fails++;
}
static int resuid(uid_t *r, uid_t *e, uid_t *s) { return getresuid(r, e, s); }
static int resgid(gid_t *r, gid_t *e, gid_t *s) { return getresgid(r, e, s); }

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    uid_t r, e, s; gid_t gr, ge, gs;

    /* T1: born root, all zero */
    chk("T1", resuid(&r, &e, &s) == 0 && r == 0 && e == 0 && s == 0 &&
              resgid(&gr, &ge, &gs) == 0 && gr == 0 && ge == 0 && gs == 0 &&
              getuid() == 0 && geteuid() == 0 && getgid() == 0 && getegid() == 0);

    /* T2: root drops euid only via setresuid */
    errno = 0; int a = setresuid(-1, 65534, -1); int ae = errno;
    resuid(&r, &e, &s);
    printf("P115 D2 a=%d errno=%d uid=%d euid=%d res=%d,%d,%d\n", a, ae, (int)getuid(), (int)geteuid(), (int)r, (int)e, (int)s);
    chk("T2", a == 0 && geteuid() == 65534 && getuid() == 0 &&
              r == 0 && e == 65534 && s == 0);

    /* T3: regain root euid from saved uid */
    a = setresuid(-1, 0, -1);
    chk("T3", a == 0 && geteuid() == 0);

    /* T4: seteuid round trip (musl seteuid -> setresuid) */
    errno = 0; a = seteuid(65534); int a4e = errno;
    printf("P115 D4 seteuid rc=%d errno=%d euid=%d\n", a, a4e, (int)geteuid());
    int b = (geteuid() == 65534);
    int c = seteuid(0);
    chk("T4", a == 0 && b && c == 0 && geteuid() == 0);

    /* T5 (child): full drop is irrevocable — setuid(0)/setresuid back must EPERM */
    pid_t p = fork();
    if (p == 0) {
        errno = 0; int q = setresuid(65534, 65534, 65534); int qe = errno;
        printf("P115 D5 drop rc=%d errno=%d euid=%d\n", q, qe, (int)geteuid());
        int ok = q == 0 && geteuid() == 65534;
        errno = 0; int x = setuid(0); int xe = errno;
        printf("P115 D5 regain rc=%d errno=%d\n", x, xe);
        ok = ok && x == -1 && xe == EPERM;
        errno = 0; int y = setresuid(-1, 0, -1); int ye = errno;
        ok = ok && y == -1 && ye == EPERM && geteuid() == 65534;
        _exit(ok ? 0 : 1);
    }
    int st; waitpid(p, &st, 0);
    chk("T5", WIFEXITED(st) && WEXITSTATUS(st) == 0 && geteuid() == 0);

    /* T6: setreuid saved-uid rules */
    a = setreuid(-1, 1000);                       /* euid 0->1000 (!= ruid) => suid := 1000 */
    int ok6 = a == 0 && resuid(&r, &e, &s) == 0 && r == 0 && e == 1000 && s == 1000;
    a = setreuid(-1, 0);                          /* euid back to ruid => suid unchanged */
    ok6 = ok6 && a == 0 && resuid(&r, &e, &s) == 0 && r == 0 && e == 0 && s == 1000;
    a = setreuid(0, 0);                           /* ruid set explicitly => suid := euid = 0 */
    ok6 = ok6 && a == 0 && resuid(&r, &e, &s) == 0 && r == 0 && e == 0 && s == 0;
    chk("T6", ok6);

    /* T7: gid mirror */
    a = setresgid(-1, 65534, -1);
    int ok7 = a == 0 && getegid() == 65534 && resgid(&gr, &ge, &gs) == 0 && gr == 0 && ge == 65534 && gs == 0;
    a = setregid(-1, 0);
    ok7 = ok7 && a == 0 && getegid() == 0;
    a = setegid(65534); int mid = (getegid() == 65534);
    a = setegid(0);
    chk("T7", ok7 && mid && a == 0 && getegid() == 0);

    /* T8 (child): /proc/self/status reflects dropped euid; fork inherits creds */
    p = fork();
    if (p == 0) {
        seteuid(65534);
        FILE *f = fopen("/proc/self/status", "r");
        char buf[2048]; size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
        if (f) fclose(f); buf[n] = 0;
        char *ul = strstr(buf, "Uid:");
        printf("P115 D8 %.40s euid=%d\n", ul ? ul : "?", (int)geteuid());
        int ok = n > 0 && strstr(buf, "Uid:\t0\t65534\t0\t65534\n") != NULL &&
                 strstr(buf, "Gid:\t0\t0\t0\t0\n") != NULL && geteuid() == 65534;
        _exit(ok ? 0 : 1);
    }
    waitpid(p, &st, 0);
    chk("T8", WIFEXITED(st) && WEXITSTATUS(st) == 0);

    printf("P115 DONE fails=%d\n", fails);
    return fails ? 1 : 0;
}
