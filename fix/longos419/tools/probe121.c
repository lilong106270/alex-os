/* o104: mmap01 isolation - does mmap/msync extend the file past EOF? */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
static long fsz(const char* p){ struct stat st; if(stat(p, &st)) return -1; return (long)st.st_size; }
int main(void){
 const char* P = "/tmp/mmprobe";
 unlink(P);
 int fd = open(P, O_RDWR | O_CREAT, 0666);
 if(fd < 0){ perror("open"); return 2; }
 if(write(fd, "hello world\n", 12) != 12){ perror("write"); return 2; }
 printf("P121 after-write size=%ld\n", fsz(P));
 char* a = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
 if(a == MAP_FAILED){ perror("mmap"); return 2; }
 printf("P121 after-mmap size=%ld beyond=%02x %02x %02x %02x\n", fsz(P),
        (unsigned char)a[12], (unsigned char)a[13], (unsigned char)a[14], (unsigned char)a[15]);
 a[12] = 'X'; a[13] = 'Y'; a[14] = 'Z';
 if(msync(a, 4096, MS_SYNC)){ perror("msync"); return 2; }
 printf("P121 after-msync size=%ld\n", fsz(P));
 int fd2 = open(P, O_RDONLY);
 char buf[64]; ssize_t n = read(fd2, buf, sizeof buf);
 printf("P121 read=%zd size=%ld\n", n, fsz(P));
 munmap(a, 4096);
 printf("P121 after-munmap size=%ld %s\n", fsz(P), fsz(P) == 12 ? "OK" : "BAD");
 close(fd); close(fd2);
 return fsz(P) == 12 ? 0 : 1;
}
