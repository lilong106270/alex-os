#define _GNU_SOURCE
#include <sys/select.h>
#include <sys/time.h>
#include <sys/types.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <time.h>

static void say(const char* s){ if(write(1, s, strlen(s)) < 0) _exit(90); }
static void num(const char* tag, long v){ char b[80]; snprintf(b, sizeof b, "%s %ld\n", tag, v); say(b); }
static long nowms(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L; }
static volatile sig_atomic_t got_usr1;
static void on_usr1(int s){ (void)s; got_usr1 = 1; }

int main(void){
 int pfd[2];
 if(pipe(pfd) != 0){ say("PIPE-FAIL\n"); return 1; }
 fd_set rf;
 struct timeval tv;
 /* 1: timeout on empty pipe, ~150ms */
 FD_ZERO(&rf); FD_SET(pfd[0], &rf);
 tv.tv_sec = 0; tv.tv_usec = 150000;
 long t0 = nowms();
 int r = select(pfd[0] + 1, &rf, NULL, NULL, &tv);
 long el = nowms() - t0;
 if(r == 0 && el >= 100 && el < 4000) say("SEL-TIMEOUT-OK\n"); else { num("SEL-TIMEOUT-BAD r", r); num("SEL-TIMEOUT-BAD el", el); }
 /* 2: ready after write */
 if(write(pfd[1], "x", 1) != 1){ say("PIPE-WRITE-FAIL\n"); return 1; }
 FD_ZERO(&rf); FD_SET(pfd[0], &rf);
 tv.tv_sec = 2; tv.tv_usec = 0;
 r = select(pfd[0] + 1, &rf, NULL, NULL, &tv);
 if(r == 1 && FD_ISSET(pfd[0], &rf)) say("SEL-READY-OK\n"); else num("SEL-READY-BAD r", r);
 char c; if(read(pfd[0], &c, 1) != 1){ say("PIPE-READ-FAIL\n"); return 1; }
 /* 3: regular file is always ready */
 int ff = open("/system/bin/toybox", O_RDONLY);
 if(ff < 0){ say("FILE-OPEN-FAIL\n"); return 1; }
 fd_set wf;
 FD_ZERO(&rf); FD_SET(ff, &rf);
 FD_ZERO(&wf); FD_SET(ff, &wf);
 tv.tv_sec = 0; tv.tv_usec = 0;
 r = select(ff + 1, &rf, &wf, NULL, &tv);
 if(r == 2 && FD_ISSET(ff, &rf) && FD_ISSET(ff, &wf)) say("SEL-FILE-OK\n"); else num("SEL-FILE-BAD r", r);
 close(ff);
 /* 4: pure sleep select(0, ..., 200ms) */
 tv.tv_sec = 0; tv.tv_usec = 200000;
 t0 = nowms();
 r = select(0, NULL, NULL, NULL, &tv);
 el = nowms() - t0;
 if(r == 0 && el >= 150 && el < 4000) say("SEL-SLEEP-OK\n"); else { num("SEL-SLEEP-BAD r", r); num("SEL-SLEEP-BAD el", el); }
 /* 5: EBADF for an unopened fd in the set */
 FD_ZERO(&rf); FD_SET(30, &rf);
 tv.tv_sec = 0; tv.tv_usec = 0;
 errno = 0;
 r = select(31, &rf, NULL, NULL, &tv);
 if(r == -1 && errno == EBADF) say("SEL-EBADF-OK\n"); else { num("SEL-EBADF-BAD r", r); num("SEL-EBADF-BAD errno", errno); }
 /* 6: pselect timeout on empty pipe */
 struct timespec ts; ts.tv_sec = 0; ts.tv_nsec = 150000000L;
 FD_ZERO(&rf); FD_SET(pfd[0], &rf);
 t0 = nowms();
 r = pselect(pfd[0] + 1, &rf, NULL, NULL, &ts, NULL);
 el = nowms() - t0;
 if(r == 0 && el >= 100 && el < 4000) say("PSEL-TIMEOUT-OK\n"); else { num("PSEL-TIMEOUT-BAD r", r); num("PSEL-TIMEOUT-BAD el", el); }
 /* 7: pselect EINTR: SIGUSR1 pending+blocked, pselect mask unblocks it */
 struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = on_usr1;
 sigaction(SIGUSR1, &sa, NULL);
 sigset_t blk, unblk;
 sigemptyset(&blk); sigaddset(&blk, SIGUSR1);
 sigprocmask(SIG_BLOCK, &blk, NULL);
 raise(SIGUSR1);
 sigemptyset(&unblk);
 FD_ZERO(&rf); FD_SET(pfd[0], &rf);
 ts.tv_sec = 5; ts.tv_nsec = 0;
 errno = 0;
 r = pselect(pfd[0] + 1, &rf, NULL, NULL, &ts, &unblk);
 if(r == -1 && errno == EINTR) say("PSEL-EINTR-OK\n"); else { num("PSEL-EINTR-BAD r", r); num("PSEL-EINTR-BAD errno", errno); }
 say("SELPROBE-DONE\n");
 return 0;
}
