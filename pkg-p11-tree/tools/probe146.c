/* o120 probe146: LTP tst_checkpoint pattern in miniature - a
 * MAP_SHARED file page + futex WAIT/WAKE between parent and child.
 * Prints elapsed ticks so a slow-poll futex is distinguishable from
 * a lost wake. Variants: A = shared file mapping (LTP's way),
 * B = MAP_SHARED anonymous (control). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#define FUTEX_WAIT 0
#define FUTEX_WAKE 1

static long now_ms(void){
 struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
 return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}
static int futex_op(int *uaddr, int op, int val, const struct timespec *t){
 return syscall(SYS_futex, uaddr, op, val, t, NULL, 0);
}

static int run_case(const char *tag, int *page){
 *page = 0;
 long t0 = now_ms();
 pid_t pid = fork();
 if(pid == 0){
  usleep(200 * 1000);
  __atomic_store_n(page, 1, __ATOMIC_SEQ_CST);
  int r = futex_op(page, FUTEX_WAKE, 1, NULL);
  fprintf(stderr, "child %s store+wake r=%d errno=%d\n", tag, r, errno);
  _exit(0);
 }
 struct timespec ts = { 5, 0 };
 int r = futex_op(page, FUTEX_WAIT, 0, &ts);
 long el = now_ms() - t0;
 int e = errno;
 int st; waitpid(pid, &st, 0);
 printf("%s: wait r=%d errno=%d val=%d elapsed=%ldms %s\n",
        tag, r, e, *page, el, (r == 0 && *page == 1) ? "OK" : "BAD");
 fflush(stdout);
 return (r == 0 && *page == 1 && el < 4000) ? 0 : 1;
}

int main(void){
 int bad = 0;
 /* A: file-backed MAP_SHARED (what LTP checkpoint does) */
 int fd = open("/tmp/p146-checkpoint", O_CREAT | O_RDWR | O_TRUNC, 0600);
 if(fd < 0){ perror("open"); return 2; }
 if(ftruncate(fd, 4096)){ perror("ftruncate"); return 2; }
 int *a = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
 if(a == MAP_FAILED){ perror("mmap file"); return 2; }
 bad |= run_case("A-file", a);
 /* B: anonymous MAP_SHARED control */
 int *b = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
               MAP_SHARED | MAP_ANONYMOUS, -1, 0);
 if(b == MAP_FAILED){ perror("mmap anon"); return 2; }
 bad |= run_case("B-anon", b);
 printf("P146 %s\n", bad ? "FAIL" : "PASS");
 return bad;
}
