/* o228b: readlink03/getcwd03 case replication probe. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>

static void prep(const char *d) {
    mkdir(d, 0777);
    chdir(d);
}

int main(void) {
    char buf[256];
    prep("/tmp/rl228");
    mkdir("test_dir_1", 0777);
    int fd = open("test_dir_1/test_file_1", O_CREAT | O_WRONLY, 0666); if (fd >= 0) close(fd);
    symlink("test_dir_1/test_file_1", "test_dir_1/slink_file_1");
    chmod("test_dir_1", 0444);
    fd = open("test_file_2", O_CREAT | O_WRONLY, 0666); if (fd >= 0) close(fd);
    symlink("test_file_2", "slink_file_2");
    mkdir("test_eloop", 0777);
    symlink("../test_eloop", "test_eloop/test_eloop");

    errno = 0;
    ssize_t r = readlink("slink_file_2", buf, 0);
    printf("RLB BUFSIZE0 ret=%d errno=%d\n", (int)r, errno); fflush(stdout);

    char eloop[600]; strcpy(eloop, ".");
    for (int i = 0; i < 43; i++) strcat(eloop, "/test_eloop");
    errno = 0;
    r = readlink(eloop, buf, sizeof(buf));
    printf("RLB ELOOP ret=%d errno=%d\n", (int)r, errno); fflush(stdout);

    mkdir("realdir", 0777);
    symlink("realdir", "linkdir");
    if (chdir("linkdir") == 0) {
        char cw[512];
        if (getcwd(cw, sizeof(cw))) printf("RLB GETCWD %s\n", cw);
        else printf("RLB GETCWD FAIL errno=%d\n", errno);
        chdir("..");
    } else printf("RLB CHDIRLINK FAIL errno=%d\n", errno);
    fflush(stdout);

    { static const int ks[] = {2, 20, 40, 41, 42, 43};
      for (unsigned ki = 0; ki < sizeof(ks)/sizeof(ks[0]); ki++) {
        char ep[600]; strcpy(ep, ".");
        for (int i = 0; i < ks[ki]; i++) strcat(ep, "/test_eloop");
        errno = 0;
        ssize_t r2 = readlink(ep, buf, sizeof(buf));
        printf("RLB K%d ret=%d errno=%d\n", ks[ki], (int)r2, errno); fflush(stdout);
      } }
    errno = 0;
    long rr = syscall(267, -100, "slink_file_2", buf, 0);
    printf("RLB RAW267-ZERO ret=%d errno=%d\n", (int)rr, errno); fflush(stdout);
    errno = 0;
    rr = syscall(89, "slink_file_2", buf, 0);
    printf("RLB RAW89-ZERO ret=%d errno=%d\n", (int)rr, errno); fflush(stdout);
    errno = 0;
    rr = readlink("test_file_2", buf, sizeof(buf));
    printf("RLB REGFILE ret=%d errno=%d\n", (int)rr, errno); fflush(stdout);

    if (setuid(65534) == 0) {
        errno = 0;
        r = readlink("test_dir_1/slink_file_1", buf, sizeof(buf));
        printf("RLB EACCES ret=%d errno=%d\n", (int)r, errno); fflush(stdout);
    } else printf("RLB SETUID FAIL errno=%d\n", errno);
    printf("P228B_DONE\n"); fflush(stdout);
    return 0;
}
