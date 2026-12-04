#define _GNU_SOURCE
#include <sys/syscall.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

static void say(const char* s){ if(write(1, s, strlen(s)) < 0) _exit(90); }
static void num(const char* tag, long v){ char b[80]; snprintf(b, sizeof b, "%s %ld\n", tag, v); say(b); }

int main(void){
 int fd = syscall(SYS_memfd_create, "o73mem", 0);
 if(fd < 0){ num("MFD-CREATE-FAIL errno", errno); return 1; }
 say("MFD-CREATE-OK\n");
 const char* msg = "MEMFD-DATA-42";
 if(write(fd, msg, strlen(msg)) != (long)strlen(msg)){ say("MFD-WRITE-FAIL\n"); return 1; }
 char rb[64]; memset(rb, 0, sizeof rb);
 long n = syscall(SYS_pread64, fd, rb, sizeof rb - 1, 0);
 if(n == (long)strlen(msg) && !strcmp(rb, msg)) say("MFD-READBACK-OK\n"); else num("MFD-READBACK-BAD n", n);
 struct stat st;
 if(ftruncate(fd, 8192) == 0 && fstat(fd, &st) == 0 && st.st_size == 8192) say("MFD-TRUNC-OK\n"); else say("MFD-TRUNC-BAD\n");
 if(lseek(fd, 0, SEEK_SET) == 0) say("MFD-SEEK-OK\n"); else say("MFD-SEEK-BAD\n");
 void* mp = mmap(0, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
 if(mp != MAP_FAILED && !memcmp(mp, msg, strlen(msg))) say("MFD-MMAP-OK\n"); else say("MFD-MMAP-BAD\n");
 long seals = fcntl(fd, F_GET_SEALS);
 if(seals == F_SEAL_SEAL) say("MFD-SEALS-OK\n"); else num("MFD-SEALS-BAD", seals);
 int fd2 = syscall(SYS_memfd_create, "o73seal", MFD_ALLOW_SEALING);
 if(fd2 >= 0){
  long r = fcntl(fd2, F_ADD_SEALS, F_SEAL_WRITE);
  char wb = 'x';
  errno = 0;
  long w = write(fd2, &wb, 1);
  if(r == 0 && fcntl(fd2, F_GET_SEALS) == F_SEAL_WRITE && w == -1 && errno == EPERM) say("MFD-SEAL-OK\n");
  else { num("MFD-SEAL-BAD w", w); num("MFD-SEAL-BAD errno", errno); }
  close(fd2);
 } else say("MFD-SEAL-CREATE-BAD\n");
 close(fd);

 int rf = open("/rn_a.txt", O_CREAT | O_WRONLY, 0644);
 if(rf < 0){ num("RN-CREATE-FAIL errno", errno); return 1; }
 if(write(rf, "RN42", 4) != 4){ say("RN-WRITE-FAIL\n"); return 1; }
 close(rf);
 long rr = syscall(SYS_renameat, AT_FDCWD, "/rn_a.txt", AT_FDCWD, "/rn_b.txt");
 if(rr != 0){ num("RN-FAIL ret", rr); return 1; }
 int af = open("/rn_a.txt", O_RDONLY);
 if(af >= 0){ say("RENAME-SRC-STILL-THERE\n"); close(af); return 1; }
 int bf = open("/rn_b.txt", O_RDONLY);
 char bb[8]; memset(bb, 0, sizeof bb);
 if(bf >= 0 && read(bf, bb, 4) == 4 && !memcmp(bb, "RN42", 4)) say("RENAME-OK\n"); else say("RENAME-BAD\n");
 if(bf >= 0) close(bf);
 errno = 0;
 long r2 = syscall(SYS_renameat2, AT_FDCWD, "/rn_b.txt", AT_FDCWD, "/rn_b.txt", 1);
 if(r2 == -1 && errno == EEXIST) say("RENAME2-NOREPLACE-OK\n"); else { num("RN2-BAD ret", r2); num("RN2-BAD errno", errno); }

 int sf = open("/proc/self/status", O_RDONLY);
 if(sf < 0){ num("STATUS-OPEN-FAIL errno", errno); return 1; }
 char sb[1024]; memset(sb, 0, sizeof sb);
 long sn = read(sf, sb, sizeof sb - 1);
 close(sf);
 if(sn > 0 && strstr(sb, "Name:")){
  char want[32]; snprintf(want, sizeof want, "Pid:\t%ld", (long)getpid());
  if(strstr(sb, want)) say("STATUS-OK\n");
  else { say("STATUS-PID-MISMATCH\n"); say(sb); }
 } else say("STATUS-BAD\n");
 say("MFDPROBE-DONE\n");
 return 0;
}
