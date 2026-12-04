/* probe126 - o104: /proc/<pid>/stat state letter across 3 generations.
 * Parent sleeps; child fopen("/proc/<ppid>/stat") must succeed and the
 * state field must be 'S' (sleeping) - LTP tst_process_state_wait2 core. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
int main(void){
  pid_t c = fork();
  if(c == 0){
    char path[64]; snprintf(path, sizeof path, "/proc/%d/stat", (int)getppid());
    FILE* f = fopen(path, "r");
    if(!f){ printf("P126 fopen FAIL\n"); _exit(1); }
    char buf[512]; size_t n = fread(buf, 1, sizeof buf - 1, f); fclose(f);
    if(!n){ printf("P126 read FAIL\n"); _exit(1); }
    buf[n] = 0;
    char* rp = strrchr(buf, ')');
    char st = rp ? rp[2] : '?';
    printf("P126 state=%c\n", st);
    _exit(st == 'S' ? 0 : 2);
  }
  sleep(3);
  int wst; waitpid(c, &wst, 0);
  int ok = WIFEXITED(wst) && WEXITSTATUS(wst) == 0;
  printf(ok ? "P126-OK\n" : "P126-BAD\n");
  return ok ? 0 : 1;
}
