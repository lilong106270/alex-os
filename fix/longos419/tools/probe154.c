/* o124 probe154: >4 GiB files - i_size_high + triple-indirect blocks.
 * Mode A (no /big): create, sparse-fill to 4.6 GB, write pattern blocks
 * at the direct/indirect boundaries and deep in triple territory,
 * verify, partial-truncate inside the triple region (boundary mid +
 * boundary leaf), truncate to 100 (full triple drop), then recreate
 * the big file and leave it for the reboot fsck check.
 * Mode B (/big exists): verify size + all spots, unlink. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>

static const unsigned long long T0 = 4299210752ULL;   /* first triple byte offset: (12+1024+1024^2)*4096 */
static const unsigned long long FSIZE = 4600000000ULL;
static int fails = 0;
#define CK(cond, ...) do{ if(cond){ printf("ok: "); printf(__VA_ARGS__); printf("\n"); } else { printf("FAIL: "); printf(__VA_ARGS__); printf(" (errno=%d)\n", errno); fails++; } fflush(stdout); }while(0)

static unsigned char wbuf[4096], rbuf[4096];
static void pat(unsigned long long off, unsigned char* b){
 memcpy(b, "P154", 4); memcpy(b + 4, &off, 8);
 for(int i = 12; i < 4096; i++) b[i] = (unsigned char)((off >> 12) + i);
}
static void w_at(int fd, unsigned long long off){
 pat(off, wbuf);
 CK(pwrite(fd, wbuf, 4096, (off_t)off) == 4096, "pwrite @%llu", off);
}
static void v_at(int fd, unsigned long long off, int len){
 pat(off, wbuf);
 memset(rbuf, 0, sizeof rbuf);
 ssize_t n = pread(fd, rbuf, len, (off_t)off);
 CK(n == len && !memcmp(rbuf, wbuf, len), "verify @%llu len=%d (got %zd)", off, len, n);
}
static void spots(int fd){
 w_at(fd, 0);
 w_at(fd, T0 - 4096);          /* last double-indirect block */
 w_at(fd, T0);                 /* first triple block */
 w_at(fd, T0 + 8192);          /* triple, leaf 0 block 2 */
 w_at(fd, 4499996416ULL);      /* deep triple */
 w_at(fd, FSIZE - 4096);       /* tail block */
}
static void vspots(int fd){
 v_at(fd, 0, 4096);
 v_at(fd, T0 - 4096, 4096);
 v_at(fd, T0, 4096);
 v_at(fd, T0 + 8192, 4096);
 v_at(fd, 4499996416ULL, 4096);
 v_at(fd, FSIZE - 4096, 4096);
}
int main(void){
 struct stat st;
 if(stat("/big", &st) != 0){
  /* ---- mode A ---- */
  int fd = open("/big", O_CREAT | O_RDWR, 0644);
  CK(fd >= 0, "create /big");
  if(fd < 0) return 1;
  CK(ftruncate(fd, (off_t)FSIZE) == 0, "ftruncate to %llu", FSIZE);
  CK(fstat(fd, &st) == 0 && (unsigned long long)st.st_size == FSIZE, "size after grow = %lld", (long long)st.st_size);
  spots(fd);
  vspots(fd);
  unsigned long long tr1 = T0 + 8192 + 100;
  CK(ftruncate(fd, (off_t)tr1) == 0, "partial truncate inside triple -> %llu", tr1);
  CK(fstat(fd, &st) == 0 && (unsigned long long)st.st_size == tr1, "size after trunc1 = %lld", (long long)st.st_size);
  v_at(fd, T0, 4096);
  v_at(fd, T0 + 8192, 100);
  CK(ftruncate(fd, 100) == 0, "truncate to 100 (full drop)");
  CK(fstat(fd, &st) == 0 && st.st_size == 100, "size after trunc2 = %lld", (long long)st.st_size);
  v_at(fd, 0, 100);
  CK(ftruncate(fd, (off_t)FSIZE) == 0, "regrow to %llu", FSIZE);
  spots(fd);
  vspots(fd);
  close(fd);
  printf("P154A %s (fails=%d)\n", fails ? "FAIL" : "PASS", fails);
  fflush(stdout);
  return fails != 0;
 }
 /* ---- mode B: after reboot, file must be intact and fsck-clean ---- */
 CK((unsigned long long)st.st_size == FSIZE, "size after reboot = %lld", (long long)st.st_size);
 int fd = open("/big", O_RDWR);
 CK(fd >= 0, "reopen /big");
 if(fd < 0) return 1;
 vspots(fd);
 close(fd);
 CK(unlink("/big") == 0, "unlink /big");
 printf("P154B %s (fails=%d)\n", fails ? "FAIL" : "PASS", fails);
 fflush(stdout);
 return fails != 0;
}
