/* probe174init - o146: the /init of the pilot container rootfs.
   Runs INSIDE the container view (own UTS + mount ns, pivoted
   root) and self-checks: hostname, rootfs identity, host-root
   isolation, and a marker write the host side verifies. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/utsname.h>

static int fails;
static void chk(const char *name, int ok) {
    printf("CTR %s %s\n", name, ok ? "PASS" : "FAIL");
    fflush(stdout);
    if (!ok) fails++;
}

int main(void) {
    struct utsname u;
    uname(&u);
    chk("in-hostname", strcmp(u.nodename, "box1") == 0);

    char b[64];
    int fd = open("/etc/ctr-id", O_RDONLY);
    int n = fd >= 0 ? read(fd, b, sizeof b - 1) : -1;
    if (fd >= 0) close(fd);
    if (n < 0) n = 0;
    b[n] = 0;
    chk("in-rootfs-id", strcmp(b, "alexos-container-1") == 0);

    errno = 0;
    fd = open("/p172", O_RDONLY);   /* a file of the HOST root: must be invisible here */
    chk("in-isolated", fd < 0 && errno == ENOENT);
    if (fd >= 0) close(fd);

    fd = open("/marker", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int ok = fd >= 0;
    if (ok) { ok = write(fd, "from-box1", 9) == 9; close(fd); }
    chk("in-marker-write", ok);

    printf("CTR in-done\n");
    fflush(stdout);
    return fails ? 1 : 0;
}
