/* o120 probe148: write(fd, NULL, 0) on an O_RDWR|O_CREAT file fd. */
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <sys/mman.h>
int main(void){
 int fd = open("/tmp/w02file", O_RDWR | O_CREAT, 0700);
 if(fd < 0){ perror("open"); return 2; }
 errno = 0;
 long w = write(fd, NULL, 0);
 printf("write(NULL,0)=%ld errno=%d(%s)\n", w, errno, strerror(errno));
 errno = 0;
 long w2 = write(fd, "x", 1);
 printf("write(x,1)=%ld errno=%d\n", w2, errno);
 errno = 0;
 long r = read(fd, NULL, 0);
 printf("read(NULL,0)=%ld errno=%d(%s)\n", r, errno, strerror(errno));
 /* MAP_ANONYMOUS with a nonsense fd (read02 setup): fd must be ignored */
 void *p = mmap(0, 1, PROT_NONE, 0x22 /*MAP_PRIVATE|MAP_ANONYMOUS*/, 0, 0);
 printf("mmap-anon-fd0=%s errno=%d\n", p == MAP_FAILED ? "FAIL" : "OK", errno);
 printf("P148 %s\n", (w == 0 && w2 == 1 && r == 0 && p != MAP_FAILED) ? "PASS" : "FAIL");
 return 0;
}
