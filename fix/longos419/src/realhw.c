#include "realhw.h"
#include "net.h"
#include "serial.h"
#include "sched.h"
#include "version.h"

extern void *g_efi_rt;                  /* efi_main.c */
extern void system_reboot(void);        /* power.c fallback */

typedef u64 (*efi_setvar)(const u16 *, const u8 *, u32, u64, const void *);
typedef void (*efi_reset)(u32, u64, u64, void *);
/* EFI GlobalVariable GUID 8be4df61-93ca-11d2-aa0d-00e098032b8c (LE) */
static const u8 efi_global_guid[16] = {
    0x61, 0xdf, 0xe4, 0x8b, 0xca, 0x93, 0xd2, 0x11,
    0xaa, 0x0d, 0x00, 0xe0, 0x98, 0x03, 0x2b, 0x8c
};
#define EFI_VAR_NV_BS_RT 0x07u          /* NON_VOLATILE|BOOTSERVICE|RUNTIME */

bool realhw_set_bootnext(u16 entry) {
    if (!g_efi_rt) {
        serial_text("[REALHW] BootNext FAIL no runtime services\r\n");
        return false;
    }
    static const u16 name[] = {'B','o','o','t','N','e','x','t',0};
    efi_setvar setvar = (efi_setvar)(uptr)*(u64 *)((u8 *)g_efi_rt + 88);
    u64 st = setvar(name, efi_global_guid, EFI_VAR_NV_BS_RT, 2, &entry);
    serial_text("[REALHW] BootNext=");
    serial_hex32(entry);
    serial_text(st ? " FAIL\r\n" : " ok\r\n");
    return st == 0;
}

void realhw_reset(void) {
    serial_text("[REALHW] reset (firmware fallback to BootOrder)\r\n");
    if (g_efi_rt) {
        efi_reset reset = (efi_reset)(uptr)*(u64 *)((u8 *)g_efi_rt + 104);
        reset(0, 0, 0, 0);              /* EfiResetCold */
    }
    system_reboot();                    /* 8042/CF9 fallback */
    for (;;) __asm__ volatile("hlt");
}

/* ---- watchdog ---- */
static u32 wd_magic;
static volatile u64 wd_deadline;        /* sched ticks, 0 = disarmed */
#define TICKS_PER_SEC 100               /* sched tick rate (10ms) */

void realhw_watchdog_arm(u32 seconds) {
    if (wd_magic != 0x9D00u) { wd_magic = 0x9D00u; wd_deadline = 0; }
    wd_deadline = seconds ? sched_ticks_count() + (u64)seconds * TICKS_PER_SEC : 0;
    serial_text("[REALHW] watchdog ");
    if (seconds) { serial_text("armed sec="); serial_hex32(seconds); }
    else serial_text("disarmed");
    serial_text("\r\n");
}
u32 realhw_watchdog_remaining(void) {
    if (wd_magic != 0x9D00u || !wd_deadline) return 0;
    u64 now = sched_ticks_count();
    if (now >= wd_deadline) return 0;
    return (u32)((wd_deadline - now) / TICKS_PER_SEC);
}
static void watchdog_thread(void *a) {
    (void)a;
    if (wd_magic != 0x9D00u) { wd_magic = 0x9D00u; wd_deadline = 0; }
    for (;;) {
        if (wd_deadline && sched_ticks_count() >= wd_deadline) {
            serial_text("[REALHW] watchdog expired, resetting to Ubuntu\r\n");
            realhw_reset();
        }
        thread_sleep_ticks(10);
    }
}

/* ---- remote shell (TCP 2323) ---- */
static u32 rlen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static bool req(const char *a, const char *b) {
    u32 i = 0; while (a[i] && b[i]) { if (a[i] != b[i]) return false; i++; }
    return a[i] == b[i];
}
static bool rprefix(const char *a, const char *p) {
    u32 i = 0; while (p[i]) { if (a[i] != p[i]) return false; i++; } return true;
}
static u32 ratoi(const char *s) {
    u32 v = 0; while (*s >= '0' && *s <= '9') { v = v * 10 + (u32)(*s - '0'); s++; }
    return v;
}
static void send_str(int slot, const char *s) {
    net_tcp_conn_send(slot, (const u8 *)s, rlen(s));
}
static void send_u32(int slot, u32 v) {
    char b[12]; u32 i = 0;
    if (!v) b[i++] = '0';
    char rev[12]; u32 r = 0;
    while (v) { rev[r++] = (char)('0' + v % 10); v /= 10; }
    while (r) b[i++] = rev[--r];
    b[i] = 0; send_str(slot, b);
}

static void handle_cmd(int slot, char *line) {
    if (req(line, "help")) {
        send_str(slot, "status netdev watchdog <sec>|off bootnext <n> reboot-ubuntu help\n");
    } else if (req(line, "status")) {
        char ip[16]; net_format_ip(net_my_ip(), ip);
        send_str(slot, LONGOS_NAME " " LONGOS_VERSION " ip=");
        send_str(slot, ip);
        send_str(slot, " netdevs="); send_u32(slot, netdev_count());
        send_str(slot, " watchdog="); send_u32(slot, realhw_watchdog_remaining());
        send_str(slot, "\n");
    } else if (req(line, "netdev")) {
        for (u32 i = 0; i < netdev_count(); i++) {
            const char *nm = 0; u8 mc[6]; bool pr = false; u64 tx = 0, rx = 0;
            if (!netdev_info(i, &nm, mc, &pr, &tx, &rx)) continue;
            send_str(slot, "eth"); send_u32(slot, i);
            send_str(slot, " "); send_str(slot, nm ? nm : "?");
            if (pr) send_str(slot, " primary");
            send_str(slot, " tx="); send_u32(slot, (u32)tx);
            send_str(slot, " rx="); send_u32(slot, (u32)rx);
            send_str(slot, "\n");
        }
    } else if (rprefix(line, "watchdog ")) {
        if (req(line + 9, "off")) { realhw_watchdog_arm(0); send_str(slot, "watchdog off\n"); }
        else {
            u32 sec = ratoi(line + 9);
            realhw_watchdog_arm(sec);
            send_str(slot, "watchdog armed sec="); send_u32(slot, sec); send_str(slot, "\n");
        }
    } else if (rprefix(line, "bootnext ")) {
        u32 n = ratoi(line + 9);
        bool ok = realhw_set_bootnext((u16)n);
        send_str(slot, ok ? "bootnext ok\n" : "bootnext FAIL\n");
    } else if (req(line, "reboot-ubuntu")) {
        send_str(slot, "resetting\n");
        realhw_reset();
    } else if (line[0]) {
        send_str(slot, "unknown command (help)\n");
    }
}

static void shell_thread(void *a) {
    (void)a;
    /* wait for network */
    for (u32 t = 0; t < 6000 && !net_present(); t++) thread_sleep_ticks(10);
    int ls = net_tcp_slot_alloc();
    if (ls <= 0 || !net_tcp_slot_bind(ls, 2323) || !net_tcp_slot_listen(ls)) {
        serial_text("[REALHW] remote shell listen FAIL\r\n");
        return;
    }
    serial_text("[REALHW] remote shell tcp/2323 listening\r\n");
    for (;;) {
        int slot = net_tcp_slot_accept(ls, 100000);
        if (slot <= 0) continue;
        serial_text("[REALHW] remote shell connect\r\n");
        send_str(slot, LONGOS_NAME " remote shell (help)\n> ");
        char line[128]; u32 ln = 0;
        for (;;) {
            u8 buf[64];
            int n = net_tcp_conn_read(slot, buf, sizeof(buf), 100000);
            if (n <= 0) break;
            bool quit = false;
            for (int i = 0; i < n; i++) {
                char ch = (char)buf[i];
                if (ch == '\n' || ch == '\r') {
                    if (ln) {
                        line[ln] = 0;
                        if (req(line, "quit") || req(line, "exit")) quit = true;
                        else handle_cmd(slot, line);
                        ln = 0;
                        if (!quit) send_str(slot, "> ");
                    }
                } else if (ln < sizeof(line) - 1) line[ln++] = ch;
            }
            if (quit) break;
        }
        net_tcp_conn_close(slot);
        net_tcp_slot_free(slot);
        serial_text("[REALHW] remote shell disconnect\r\n");
    }
}

void realhw_init(void) {
    thread_create("watchdog", watchdog_thread, 0);
    thread_create("rshell", shell_thread, 0);
    serial_text("[REALHW] init watchdog+remote-shell\r\n");
}
