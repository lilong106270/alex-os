#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/syscall.h>
struct dent64 { unsigned long long ino; unsigned long long off; unsigned short reclen; unsigned char type; char name[]; };
static void list(const char* path){
 int fd = open(path, O_RDONLY | O_DIRECTORY);
 if(fd < 0){ printf("DENT-OPEN-FAIL %s\n", path); return; }
 char buf[1024]; int n = 0;
 for(;;){
  long r = syscall(SYS_getdents64, fd, buf, sizeof(buf));
  if(r < 0){ printf("DENT-ERR %s %ld\n", path, r); break; }
  if(r == 0) break;
  long pos = 0;
  while(pos < r){ struct dent64* d = (void*)(buf + pos); printf("DENT %s %d\n", d->name, d->type); n++; pos += d->reclen; }
 }
 lseek(fd, 0, SEEK_SET);
 long r = syscall(SYS_getdents64, fd, buf, sizeof(buf));
 printf("DENT-REWIND %s %ld\n", path, r > 0 ? 1L : r);
 close(fd);
 printf("DENT-COUNT %s %d\n", path, n);
}
int main(void){
 int fd = open("/system", O_RDONLY | O_DIRECTORY);
 char tiny[16];
 long r = syscall(SYS_getdents64, fd, tiny, sizeof(tiny));
 printf("DENT-TINY %ld\n", r);
 close(fd);
 list("/system");
 list("/system/bin");
 list("/");
 printf("DENTS-DONE\n");
 return 0;
}
