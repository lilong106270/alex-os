/* o122 probe150: /proc + /sys completion.
 * Reads every new global file and checks shape/content anchors;
 * walks /proc, /proc/sys/kernel, /sys/class/net, /sys/class/block
 * with getdents and confirms the expected children appear; stats a
 * few paths for file-vs-dir correctness. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>

static int fails = 0;
#define CK(cond, ...) do{ if(cond){ printf("ok: "); printf(__VA_ARGS__); printf("\n"); } else { printf("FAIL: "); printf(__VA_ARGS__); printf(" (errno=%d)\n", errno); fails++; } }while(0)

static int slurp(const char *path, char *buf, int cap){
 int fd = open(path, O_RDONLY);
 if(fd < 0) return -1;
 int n = read(fd, buf, cap - 1);
 close(fd);
 if(n < 0) return -1;
 buf[n] = 0;
 return n;
}
static int has(const char *hay, const char *needle){ return strstr(hay, needle) != NULL; }
static int dir_has(const char *path, const char *name){
 DIR *d = opendir(path);
 if(!d) return 0;
 struct dirent *e; int found = 0;
 while((e = readdir(d))){ if(!strcmp(e->d_name, name)){ found = 1; break; } }
 closedir(d);
 return found;
}

int main(void){
 char b[1200];
 CK(slurp("/proc/sys/kernel/pid_max", b, sizeof b) > 0 && atoi(b) == 32768, "pid_max = %s", b);
 CK(slurp("/proc/cpuinfo", b, sizeof b) > 0 && has(b, "processor") && has(b, "model name"), "cpuinfo has processor+model");
 CK(slurp("/proc/filesystems", b, sizeof b) > 0 && has(b, "ext2"), "filesystems lists ext2");
 CK(slurp("/proc/version", b, sizeof b) > 0 && has(b, "Linux version 6.9"), "version: %s", b);
 float up = -1; CK(slurp("/proc/uptime", b, sizeof b) > 0 && (up = atof(b)) > 0, "uptime parses (%f)", up);
 CK(slurp("/proc/loadavg", b, sizeof b) > 0 && has(b, "0.00 0.00 0.00"), "loadavg shape");
 CK(slurp("/proc/sys/kernel/hostname", b, sizeof b) > 0 && has(b, "alexos"), "hostname alexos");
 CK(slurp("/proc/sys/kernel/osrelease", b, sizeof b) > 0 && has(b, "6.9"), "osrelease 6.9");
 CK(slurp("/proc/stat", b, sizeof b) > 0 && has(b, "cpu ") && has(b, "btime"), "proc stat has cpu+btime");
 CK(slurp("/proc/net/dev", b, sizeof b) > 0 && has(b, "eth0"), "net/dev has eth0");

 CK(dir_has("/proc", "cpuinfo") && dir_has("/proc", "sys") && dir_has("/proc", "self"), "/proc lists cpuinfo/sys/self");
 char self[32]; snprintf(self, sizeof self, "%d", (int)getpid());
 CK(dir_has("/proc", self), "/proc lists own pid %s", self);
 CK(dir_has("/proc/sys/kernel", "pid_max"), "/proc/sys/kernel lists pid_max");
 CK(dir_has("/sys/class/net", "eth0") && dir_has("/sys/class/net", "lo"), "/sys/class/net lists eth0+lo");
 CK(dir_has("/sys/class/block", "nvme0n1"), "/sys/class/block lists nvme0n1");

 CK(slurp("/sys/class/net/eth0/mtu", b, sizeof b) > 0 && atoi(b) == 1500, "eth0 mtu 1500");
 CK(slurp("/sys/class/net/eth0/operstate", b, sizeof b) > 0 && has(b, "up"), "eth0 operstate up");
 CK(slurp("/sys/class/net/eth0/address", b, sizeof b) > 0 && strlen(b) >= 17 && b[2] == ':', "eth0 address %s", b);
 CK(slurp("/sys/class/net/lo/type", b, sizeof b) > 0 && atoi(b) == 772, "lo type 772");
 long sz = -1; CK(slurp("/sys/class/block/nvme0n1/size", b, sizeof b) > 0 && (sz = atol(b)) > 1000000, "nvme0n1 size sectors = %ld", sz);
 CK(slurp("/sys/devices/system/cpu/online", b, sizeof b) > 0 && b[0] == '0', "cpu online: %s", b);

 struct stat st;
 CK(stat("/proc/cpuinfo", &st) == 0 && S_ISREG(st.st_mode), "stat cpuinfo is a file");
 CK(stat("/proc/sys/kernel", &st) == 0 && S_ISDIR(st.st_mode), "stat sys/kernel is a dir");
 CK(stat("/sys/class/net/eth0", &st) == 0 && S_ISDIR(st.st_mode), "stat eth0 is a dir");
 CK(stat("/proc/nonexistent99", &st) == -1 && errno == ENOENT, "stat missing proc path ENOENT");

 printf("P150 %s (fails=%d)\n", fails ? "FAIL" : "PASS", fails);
 return fails != 0;
}
