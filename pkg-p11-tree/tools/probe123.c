/* o104: cross-process orphan accumulation (b8 batch fork-EAGAIN context).
   Round: middle child M forks K children that exit at once (zombies
   under M), M exits without waiting (zombies become orphans), root
   reaps M, then measures fresh fork capacity in a clean child. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include <errno.h>
#include <string.h>
static int capacity(void){
 int c = 0;
 for(int i = 0; i < 24; i++){
  pid_t p = fork();
  if(p < 0) break;
  if(p == 0) _exit(0);
  c++;
 }
 int st; while(wait(&st) > 0){}   /* reap the capacity children (they are ours) */
 return c;
}
static void round(int k){
 pid_t m = fork();
 if(m == 0){
  for(int i = 0; i < k; i++){ pid_t p = fork(); if(p == 0) _exit(0); if(p < 0) break; }
  _exit(0);                        /* orphans: k zombies adopted by the system */
 }
 int st; waitpid(m, &st, 0);
}
int main(void){
 int base = capacity();
 printf("P123 BASE cap=%d\n", base);
 for(int r = 1; r <= 3; r++){
  round(10);
  usleep(200000);
  int c = capacity();
  printf("P123 ROUND%d cap=%d %s\n", r, c, c == base ? "OK" : "DECAYED");
 }
 printf("P123 DONE\n");
 return 0;
}
