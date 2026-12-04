/* probe155 (o125): tick-rate measurement. Prints MONOTONIC (tick
 * based, 10 ms granularity) and REALTIME (CMOS RTC, 1 s granularity)
 * at start and after each of 6 x 10 s guest nanosleeps. The harness
 * timestamps each line's arrival on the host, giving three rates:
 * mono/host, mono/rtc, rtc/host. No PASS criteria beyond completion:
 * this probe measures, the harness interprets. */
#include <stdio.h>
#include <time.h>

static long long mono_ms(void){
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static long long rtc_s(void){
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
    return (long long)ts.tv_sec;
}

int main(void){
    long long m0 = mono_ms(), r0 = rtc_s();
    printf("P155 T0 mono=%lld rtc=%lld\n", m0, r0); fflush(stdout);
    for(int k = 1; k <= 6; k++){
        struct timespec req = {10, 0};
        nanosleep(&req, 0);
        printf("P155 STEP %d mono=%lld rtc=%lld\n", k, mono_ms(), rtc_s());
        fflush(stdout);
    }
    printf("P155 DONE dmono=%lld drtc=%lld\n", mono_ms() - m0, rtc_s() - r0);
    printf("P155 PASS\n");
    fflush(stdout);
    return 0;
}
