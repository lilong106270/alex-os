/* o130: sb feature-word discrimination probe.
 * The host harness patches the test volume BEFORE boot so that
 *   s_feature_incompat (sb+96) has FILETYPE (0x2) set, while
 *   s_feature_ro_compat (sb+100) has LARGE_FILE (0x2) CLEAR.
 * Old code read incompat from sb+100 -> has_ft=false -> guest-written
 * dirents carry byte 7 = 0. Fixed code reads sb+96 -> has_ft=true ->
 * dirents carry the real file type in ext2-spec values (2 for the dir,
 * 1 for the file -- not Linux d_type 4/8).
 * This probe only creates the entries; the host harness parses the
 * image afterwards and checks byte 7. */
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/syscall.h>

int main(void){
    long r;
    r = syscall(SYS_mkdir, "/o130t", 0755);
    printf("P165 mkdir=%ld\n", r);
    int fd = syscall(SYS_openat, -100, "/o130t/f1", O_CREAT|O_WRONLY, 0644);
    printf("P165 open=%d\n", fd);
    if (fd >= 0) { write(fd, "x", 1); close(fd); }
    printf("P165 DONE\n");
    fflush(stdout);
    return 0;
}
