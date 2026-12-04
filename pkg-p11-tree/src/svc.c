#include "types.h"
#include "svc.h"
#include "process.h"
#include "sched.h"
#include "vfs.h"
#include "serial.h"
#include "spinlock.h"

/* o147: see svc.h. Structure: ONE manager thread owns all
   spawning (the wait-ownership flag in process.c has a
   single-spawner contract) and runs a 50-tick supervision
   loop; each live service has a waiter thread that blocks in
   process_wait, reports the exit into the table, and leaves
   restart decisions to the manager. Policies: 0 never,
   1 on-failure, 2 always. Restart cooldown 200 ticks (~2 s
   at the 10 ms tick) so a crash-looper cannot hot-spin. */
#define SVC_MAX 8
#define SVC_COOLDOWN 200
#define SVC_TICK 50

typedef struct {
    char name[24];
    char cmd[192];          /* full cmdline; first token is the path */
    int  policy;
    int  state;             /* 0 stopped, 1 running, 2 cooldown */
    int  tid;               /* main tid while the process lives, else 0 */
    int  starts;
    int  last_code;
    u64  restart_due;       /* svc_now value at which a cooldown ends */
    bool want_run;
    bool kick;              /* one-shot start intent: set by config load
                               and svc start/restart, consumed by the
                               spawn. Without it the manager cannot tell
                               "stopped, stay stopped" (policy never /
                               on-failure success) from "not started yet". */
    bool restart_pending;
    bool registered;
} svc_entry_t;

static svc_entry_t svc_tab[SVC_MAX];
static spinlock_t svc_lk;
static bool svc_loaded;
static u64 svc_now;         /* coarse clock: += SVC_TICK per manager loop */

static int s_len(const char* s){ int n = 0; while(s[n]) n++; return n; }
static bool s_eq(const char* a, const char* b){ int i = 0; while(a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }
static void s_copy(char* d, const char* s, int cap){ int i = 0; while(s[i] && i < cap - 1){ d[i] = s[i]; i++; } d[i] = 0; }
static void s_cat(char* d, int cap, const char* s){ int n = s_len(d); int i = 0; while(s[i] && n + i < cap - 1){ d[n + i] = s[i]; i++; } d[n + i] = 0; }
static void s_cat_dec(char* d, int cap, int v){
    char t[16]; int i = 0; bool neg = v < 0; u32 u = neg ? (u32) -v : (u32) v;
    if(!u) t[i++] = '0';
    while(u){ t[i++] = (char) ('0' + (u % 10)); u /= 10; }
    if(neg) t[i++] = '-';
    char r[16]; int n = 0; while(i) r[n++] = t[--i]; r[n] = 0;
    s_cat(d, cap, r);
}
static void svc_log(const char* what, const char* name, const char* extra, int val){
    serial_text("[SVC] "); serial_text(what); serial_text(" "); serial_text(name);
    if(extra){ serial_text(" "); serial_text(extra); serial_text("="); serial_hex32((u32) val); }
    serial_text("\r\n");
}

static int svc_find(const char* name){
    for(int i = 0; i < SVC_MAX; i++) if(svc_tab[i].registered && s_eq(svc_tab[i].name, name)) return i;
    return -1;
}

typedef struct { int idx; int tid; } svc_wait_arg_t;
static svc_wait_arg_t svc_wait_args[SVC_MAX];

static void svc_waiter(void* arg){
    svc_wait_arg_t* wa = (svc_wait_arg_t*) arg;
    int idx = wa->idx, tid = wa->tid;
    svc_entry_t* e = &svc_tab[idx];
    int code = -1;
    process_wait(tid, &code);
    process_wait_disown(tid);
    svc_log("exit", e->name, "code", code);
    u64 fl = spin_lock(&svc_lk);
    e->last_code = code; e->tid = 0;
    if(e->restart_pending){
        e->restart_pending = false;
        if(e->want_run){ e->state = 2; e->restart_due = svc_now + SVC_COOLDOWN; }
        else e->state = 0;
    } else if(e->want_run && (e->policy == 2 || (e->policy == 1 && code != 0))){
        e->state = 2; e->restart_due = svc_now + SVC_COOLDOWN;
    } else e->state = 0;
    spin_unlock(&svc_lk, fl);
}

/* Manager-only spawn path. Returns true when a waiter took over. */
static bool svc_spawn(int idx){
    svc_entry_t* e = &svc_tab[idx];
    char path[128];
    { int i = 0; while(e->cmd[i] && e->cmd[i] != ' ' && i < 127){ path[i] = e->cmd[i]; i++; } path[i] = 0; }
    int tid = process_spawn_linux_path_owned(path, e->cmd);
    if(tid < 0){
        svc_log("spawn-fail", e->name, "rc", tid);
        u64 fl = spin_lock(&svc_lk);
        e->state = 0; e->want_run = false;   /* no hot retry loop on a bad path; operator starts it explicitly */
        spin_unlock(&svc_lk, fl);
        return false;
    }
    u64 fl = spin_lock(&svc_lk);
    e->tid = tid; e->starts++; e->state = 1; e->kick = false;
    svc_wait_args[idx].idx = idx; svc_wait_args[idx].tid = tid;
    spin_unlock(&svc_lk, fl);
    svc_log("start", e->name, "tid", tid);
    thread_create("svc-waiter", svc_waiter, &svc_wait_args[idx]);
    return true;
}

/* Split one config line "name ; cmdline ; policy" (trims spaces). */
static bool svc_parse_line(char* line){
    char* f[3]; int nf = 0;
    f[nf++] = line;
    for(char* p = line; *p && nf < 3; p++) if(*p == ';'){ *p = 0; f[nf++] = p + 1; }
    if(nf < 3) return false;
    for(int i = 0; i < 3; i++){
        while(*f[i] == ' ' || *f[i] == '\t') f[i]++;
        int n = s_len(f[i]); while(n && (f[i][n - 1] == ' ' || f[i][n - 1] == '\t' || f[i][n - 1] == '\r')) f[i][--n] = 0;
    }
    if(!f[0][0] || !f[1][0]) return false;
    int pol = s_eq(f[2], "always") ? 2 : s_eq(f[2], "on-failure") ? 1 : 0;
    u64 fl = spin_lock(&svc_lk);
    for(int i = 0; i < SVC_MAX; i++) if(!svc_tab[i].registered){
        svc_tab[i].registered = true;
        s_copy(svc_tab[i].name, f[0], sizeof svc_tab[i].name);
        s_copy(svc_tab[i].cmd, f[1], sizeof svc_tab[i].cmd);
        svc_tab[i].policy = pol;
        svc_tab[i].want_run = true;
        svc_tab[i].kick = true;
        svc_tab[i].state = 0; svc_tab[i].tid = 0; svc_tab[i].starts = 0;
        svc_tab[i].last_code = 0; svc_tab[i].restart_due = 0;
        svc_tab[i].restart_pending = false;   /* .bss is not zeroed on this boot chain: initialize every field */
        spin_unlock(&svc_lk, fl);
        return true;
    }
    spin_unlock(&svc_lk, fl);
    return false;
}

void svc_thread_fn(void* arg){
    (void) arg;
    static char buf[2048];
    int fd = -1;
    for(int tries = 0; tries < 600 && fd < 0; tries++){
        fd = vfs_open("/etc/services.txt", 0, 0);
        if(fd < 0) thread_sleep_ticks(SVC_TICK);
    }
    if(fd < 0) return;              /* no config on this volume: no services */
    long n = vfs_read(fd, buf, sizeof buf - 1);
    vfs_close(fd);
    if(n < 0) n = 0;
    buf[n] = 0;
    int count = 0;
    char* p = buf;
    while(*p){
        char* eol = p; while(*eol && *eol != '\n') eol++;
        char save = *eol; *eol = 0;
        if(p[0] && p[0] != '#') if(svc_parse_line(p)) count++;
        if(!save) break;
        p = eol + 1;
    }
    svc_loaded = true;
    svc_log("loaded", "services", "count", count);
    for(;;){
        for(int i = 0; i < SVC_MAX; i++){
            u64 fl = spin_lock(&svc_lk);
            bool due = svc_tab[i].registered && svc_tab[i].want_run
                       && ((svc_tab[i].kick && svc_tab[i].state == 0)
                           || (svc_tab[i].state == 2 && svc_now >= svc_tab[i].restart_due));
            spin_unlock(&svc_lk, fl);
            if(due) svc_spawn(i);
        }
        thread_sleep_ticks(SVC_TICK);
        svc_now += SVC_TICK;
    }
}

int svc_status_text(char* buf, int cap){
    if(cap < 1) return 0;
    buf[0] = 0;
    if(!svc_loaded){ s_cat(buf, cap, "svc: no services loaded\n"); return s_len(buf); }
    u64 fl = spin_lock(&svc_lk);
    for(int i = 0; i < SVC_MAX; i++){
        svc_entry_t* e = &svc_tab[i];
        if(!e->registered) continue;
        s_cat(buf, cap, e->name);
        s_cat(buf, cap, e->state == 1 ? " running" : e->state == 2 ? " cooldown" : " stopped");
        s_cat(buf, cap, e->policy == 2 ? " always" : e->policy == 1 ? " on-failure" : " never");
        s_cat(buf, cap, " starts="); s_cat_dec(buf, cap, e->starts);
        s_cat(buf, cap, " last="); s_cat_dec(buf, cap, e->last_code);
        s_cat(buf, cap, " tid="); s_cat_dec(buf, cap, e->tid);
        s_cat(buf, cap, "\n");
    }
    spin_unlock(&svc_lk, fl);
    return s_len(buf);
}

int svc_control(const char* verb, const char* name){
    int idx = svc_find(name);
    if(idx < 0) return -1;
    svc_entry_t* e = &svc_tab[idx];
    if(s_eq(verb, "stop")){
        u64 fl = spin_lock(&svc_lk);
        e->want_run = false; e->restart_pending = false; e->kick = false;
        if(e->state == 2) e->state = 0;
        int tid = e->tid;
        spin_unlock(&svc_lk, fl);
        if(tid) process_kill_linux(tid, 9);
        return 0;
    }
    if(s_eq(verb, "start")){
        u64 fl = spin_lock(&svc_lk);
        e->want_run = true; e->kick = true;   /* the manager loop picks it up within a tick */
        spin_unlock(&svc_lk, fl);
        return 0;
    }
    if(s_eq(verb, "restart")){
        u64 fl = spin_lock(&svc_lk);
        e->want_run = true;
        int tid = e->tid;
        if(tid) e->restart_pending = true;
        else if(e->state == 2) e->restart_due = svc_now;   /* fire now */
        else e->kick = true;                               /* stopped: one fresh start */
        spin_unlock(&svc_lk, fl);
        if(tid) process_kill_linux(tid, 9);
        return 0;
    }
    return -2;
}
