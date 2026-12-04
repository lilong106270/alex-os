/* o120 probe147: LTP ipc-region pattern, exact shape - file in a
 * tmpdir subdir, O_EXCL create, chmod, ftruncate, MAP_SHARED, close
 * fd, memset; futex array at an interior page offset; TWO fork
 * generations (main -> A -> B); B increments the counter and wakes,
 * A waits like tst_checkpoint_wait; main reads the results area.
 * Separates "store invisible" from "futex misbehaving" by printing
 * the counter value A observes after its wait. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/stat.h>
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

static volatile int *futexes;   /* at page offset 512 */
static volatile int *result;    /* at page offset 64 */

int main(void){
 char dir[] = "/tmp/LTP_p147XXXXXX";
 if(!mkdtemp(dir)){ perror("mkdtemp"); return 2; }
 char path[256];
 snprintf(path, sizeof(path), "%s/ltp_p147_%d", dir, (int)getpid());
 int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
 if(fd < 0){ perror("open"); return 2; }
 chmod(path, 0666);
 if(ftruncate(fd, 4096)){ perror("ftruncate"); return 2; }
 char *ipc = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
 if(ipc == MAP_FAILED){ perror("mmap"); return 2; }
 close(fd);
 memset(ipc, 0, 4096);
 futexes = (volatile int *)(ipc + 512);
 result = (volatile int *)(ipc + 64);

 pid_t a = fork();
 if(a == 0){
  /* A: fork B, then checkpoint-wait for B */
  pid_t b = fork();
  if(b == 0){
   usleep(200 * 1000);
   __sync_fetch_and_add(futexes, 1);
   futex_op((int *)futexes, FUTEX_WAKE, 1, NULL);
   *result = 42;
   _exit(0);
  }
  long t0 = now_ms();
  int rc = 0;
  while(*futexes == 0){
   struct timespec ts = { 10, 0 };
   int r = futex_op((int *)futexes, FUTEX_WAIT, 0, &ts);
   if(r < 0 && errno == ETIMEDOUT){ rc = 110; break; }
   if(r < 0 && errno != EAGAIN && errno != EINTR){ rc = errno; break; }
   if(now_ms() - t0 > 10000){ rc = 110; break; }
  }
  long el = now_ms() - t0;
  int st; waitpid(b, &st, 0);
  fprintf(stderr, "A: wait rc=%d futex=%d result=%d elapsed=%ldms\n",
          rc, *futexes, *result, el);
  _exit(rc == 0 && *futexes == 1 && *result == 42 ? 0 : 3);
 }
 int st; waitpid(a, &st, 0);
 int arc = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
 printf("main: A exit=%d futex=%d result=%d\n", arc, *futexes, *result);
 printf("P147 %s\n", arc == 0 ? "PASS" : "FAIL");
 fflush(stdout);
 return arc == 0 ? 0 : 1;
}
