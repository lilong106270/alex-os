/* o104 probe 7: mmap11 wedge bisection. mmap11 = detached pthreads +
 * malloc/memset + main exits. Phases run in forked children so the
 * supervisor's markers show where it stops:
 *   P1: 2 detached threads, main waits for them, exits
 *   P2: 2 detached threads, main exits while sleeper still sleeps
 *   P3: 40 detached sleepers, main exits immediately
 *   P4: 40 detached sleepers, main waits, exits                     */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/wait.h>
#include <time.h>

static void ms(int n) { struct timespec ts = { n / 1000, (long)(n % 1000) * 1000000L }; nanosleep(&ts, NULL); }
static void *sleeper(void *a) {
    (void)a;
    void *p = malloc(100 * 1024);
    if (p) memset(p, 1, 100 * 1024);
    ms(1000);
    return NULL;
}
static void *instant(void *a) { (void)a; return NULL; }

static void phase(int n) {
    pthread_attr_t at; pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_t th;
    printf("P116 P%d BEGIN\n", n);
    if (n == 1 || n == 2) {
        pthread_create(&th, &at, sleeper, NULL);
        pthread_create(&th, &at, instant, NULL);
        if (n == 1) ms(2500);
    } else {
        for (int i = 0; i < 40; i++) pthread_create(&th, &at, sleeper, NULL);
        if (n == 4) ms(2500);
    }
    printf("P116 P%d EXITING\n", n);
    _exit(0);   /* NOTE: _exit, not exit - skip atexit/stdio flush paths */
}
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    for (int n = 1; n <= 4; n++) {
        pid_t p = fork();
        if (p == 0) phase(n);
        int st; pid_t w = waitpid(p, &st, 0);
        printf("P116 P%d REAPED w=%d st=%x\n", n, (int)w, st);
    }
    printf("P116 DONE\n");
    return 0;
}
