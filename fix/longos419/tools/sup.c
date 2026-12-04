#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
#include <time.h>
int main(void){
 pid_t a = fork();
 if(a == 0){ execl("/system/bin/lowA", "lowA", (char*)0); _exit(111); }
 struct timespec ts; ts.tv_sec = 1; ts.tv_nsec = 500 * 1000 * 1000; nanosleep(&ts, 0);
 pid_t b = fork();
 if(b == 0){ execl("/system/bin/lowB", "lowB", (char*)0); _exit(112); }
 int st = 0;
 waitpid(a, &st, 0); printf("SUP-A-EXIT %d\n", WIFEXITED(st) ? WEXITSTATUS(st) : -1); fflush(stdout);
 waitpid(b, &st, 0); printf("SUP-B-EXIT %d\n", WIFEXITED(st) ? WEXITSTATUS(st) : -1); fflush(stdout);
 printf("SUP-DONE\n"); fflush(stdout);
 return 0;
}
