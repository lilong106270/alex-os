#!/usr/bin/bash
# o96 probe: timer/signal fidelity - setitimer/getitimer/alarm/pause/
# sigpending/coalescing/fork-inheritance via Python, POSIX timers via
# a header-free raw-syscall C program (no libc headers in the image).
export HOME=/tmp
python3 - <<'PYEOF'
import os, signal, time
cnt = [0]
def h(s, f):
    cnt[0] += 1
signal.signal(signal.SIGALRM, h)
# --- setitimer interval: fires at 0.3, 0.5, 0.7 over a 0.75s sleep ---
signal.setitimer(signal.ITIMER_REAL, 0.3, 0.2)
d, iv = signal.getitimer(signal.ITIMER_REAL)
if 0.15 <= iv <= 0.25 and d > 0:
    print("TM-GETITIMER", flush=True)
time.sleep(0.75)
if cnt[0] == 3:
    print("TM-ITIMER", flush=True)
# --- alarm(0) cancels the interval timer ---
signal.alarm(0)
c0 = cnt[0]
time.sleep(0.3)
if cnt[0] == c0:
    print("TM-ALARM", flush=True)
# --- pause wakes on SIGALRM ---
signal.alarm(1)
t0 = time.time()
signal.pause()
if cnt[0] == c0 + 1 and time.time() - t0 < 2.0:
    print("TM-PAUSE", flush=True)
# --- sigpending + coalescing: two raises while blocked -> one delivery ---
signal.pthread_sigmask(signal.SIG_BLOCK, [signal.SIGALRM])
os.kill(os.getpid(), signal.SIGALRM)
os.kill(os.getpid(), signal.SIGALRM)
if signal.SIGALRM in signal.sigpending():
    print("TM-PEND", flush=True)
c1 = cnt[0]
signal.pthread_sigmask(signal.SIG_UNBLOCK, [signal.SIGALRM])
time.sleep(0.15)
if cnt[0] == c1 + 1:
    print("TM-COALESCE", flush=True)
# --- fork does not inherit interval timers ---
signal.setitimer(signal.ITIMER_REAL, 5.0, 0)
pid = os.fork()
if pid == 0:
    d2, iv2 = signal.getitimer(signal.ITIMER_REAL)
    if d2 == 0.0 and iv2 == 0.0:
        print("TM-FORK", flush=True)
    os._exit(0)
os.waitpid(pid, 0)
signal.setitimer(signal.ITIMER_REAL, 0, 0)
print("TM-PY-DONE", flush=True)
PYEOF
cat > /tmp/tm105.c <<'CEOF'
/* header-free: raw syscalls only, so no libc headers are needed. */
extern long syscall(long n, ...);
static volatile long pcount = 0;
static void restorer(void){ syscall(15, 0, 0, 0, 0, 0, 0); }
static void handler(long sig){ (void)sig; pcount++; }
static void out(const char* s){ long n = 0; while(s[n]) n++; syscall(1, 1, s, n); }
static void sleep_ms(long ms){
  long ts[2]; ts[0] = ms / 1000; ts[1] = (ms % 1000) * 1000000L;
  for(int i = 0; i < 10; i++){ if(syscall(35, ts, 0) == 0) return; }
}
int main(void){
  /* rt_sigaction(SIGALRM, {handler, 0, restorer, 0}) */
  long sa[4]; sa[0] = (long)handler; sa[1] = 0; sa[2] = (long)restorer; sa[3] = 0;
  if(syscall(13, 14, sa, 0, 8) != 0){ out("TM-PT-BAD-SA\n"); return 1; }
  /* timer_create(CLOCK_MONOTONIC, {SIGEV_SIGNAL, SIGALRM}, &id) */
  long sev[8]; for(int i = 0; i < 8; i++) sev[i] = 0;
  sev[0] = 0; /* notify */ *(int*)((char*)sev + 4) = 14; /* signo */
  int id = -1;
  if(syscall(222, 1, sev, &id) != 0 || id < 1){ out("TM-PT-BAD-CREATE\n"); return 1; }
  out("TM-PT-CREATE\n");
  /* timer_settime(id, 0, {interval 0, value 0.2s}, 0) */
  long spec[4]; spec[0] = 0; spec[1] = 0; spec[2] = 0; spec[3] = 200000000L;
  if(syscall(223, id, 0, spec, 0) != 0){ out("TM-PT-BAD-SET\n"); return 1; }
  /* timer_gettime: remaining must be > 0 */
  long cur[4];
  if(syscall(224, id, cur) != 0){ out("TM-PT-BAD-GET\n"); return 1; }
  if(cur[2] > 0 || cur[3] > 0) out("TM-PT-GETTIME\n");
  sleep_ms(300);
  if(pcount == 1) out("TM-PT-FIRE\n");
  if(syscall(225, id) == 0) out("TM-PT-OVERRUN\n");
  if(syscall(226, id) != 0){ out("TM-PT-BAD-DEL\n"); return 1; }
  if(syscall(224, id, cur) == -1) out("TM-PT-DEL\n");
  out("TM-C-DONE\n");
  return 0;
}
CEOF
gcc /tmp/tm105.c -o /tmp/tm105 && /tmp/tm105
echo TM-DONE
