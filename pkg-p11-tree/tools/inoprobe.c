#define _GNU_SOURCE
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

static void say(const char* s){ if(write(1, s, strlen(s)) < 0) _exit(90); }
static void num(const char* tag, long v){ char b[80]; snprintf(b, sizeof b, "%s %ld\n", tag, v); say(b); }

static int ifd;
struct ev { int wd; unsigned mask; unsigned cookie; char name[64]; };
static struct ev evs[96];
static int nev;
static void drain(void){
 char buf[4096];
 for(int tries = 0; tries < 30; tries++){
  ssize_t n = read(ifd, buf, sizeof buf);
  if(n <= 0){ if(nev) return; usleep(50000); continue; }
  for(char* p = buf; p < buf + n;){
   struct inotify_event* e = (struct inotify_event*)p;
   if(nev < 96){
    evs[nev].wd = e->wd; evs[nev].mask = e->mask; evs[nev].cookie = e->cookie;
    memset(evs[nev].name, 0, 64);
    if(e->len) memcpy(evs[nev].name, e->name, e->len < 63 ? e->len : 63);
    nev++;
   }
   p += sizeof(struct inotify_event) + e->len;
  }
  return;
 }
}
static int find_ev(int wd, unsigned bit, const char* name){
 for(int i = 0; i < nev; i++)
  if(evs[i].wd == wd && (evs[i].mask & bit) && (!name || !strcmp(evs[i].name, name))) return i;
 return -1;
}

int main(void){
 ifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
 if(ifd < 0){ num("INIT-FAIL errno", errno); return 1; }
 if(mkdir("/wdir", 0755) != 0 && errno != EEXIST){ num("MKDIR-FAIL errno", errno); return 1; }
 int wd_dir = inotify_add_watch(ifd, "/wdir", IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_MODIFY | IN_CLOSE_WRITE | IN_OPEN);
 if(wd_dir < 1){ num("WD-FAIL", wd_dir); return 1; }
 say("WD-OK\n");
 int fd = open("/wdir/a.txt", O_CREAT | O_WRONLY, 0644);
 if(fd < 0){ num("CREATE-FAIL errno", errno); return 1; }
 if(write(fd, "hi", 2) != 2){ say("WRITE-FAIL\n"); return 1; }
 close(fd);
 nev = 0; drain();
 if(find_ev(wd_dir, IN_CREATE, "a.txt") >= 0) say("IN-CREATE-OK\n"); else say("IN-CREATE-BAD\n");
 if(find_ev(wd_dir, IN_CLOSE_WRITE, "a.txt") >= 0) say("IN-CLOSE-OK\n"); else say("IN-CLOSE-BAD\n");
 int wd_file = inotify_add_watch(ifd, "/wdir/a.txt", IN_MODIFY | IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF);
 if(wd_file >= 1 && wd_file != wd_dir) say("WDF-OK\n"); else num("WDF-BAD", wd_file);
 fd = open("/wdir/a.txt", O_WRONLY | O_APPEND);
 if(fd < 0){ say("APPEND-OPEN-FAIL\n"); return 1; }
 if(write(fd, "!", 1) != 1){ say("APPEND-WRITE-FAIL\n"); return 1; }
 close(fd);
 nev = 0; drain();
 if(find_ev(wd_file, IN_MODIFY, "") >= 0 || find_ev(wd_file, IN_CLOSE_WRITE, "") >= 0) say("IN-FWRITE-OK\n"); else say("IN-FWRITE-BAD\n");
 if(rename("/wdir/a.txt", "/wdir/b.txt") != 0){ num("RENAME-FAIL errno", errno); return 1; }
 nev = 0; drain();
 int fi = find_ev(wd_dir, IN_MOVED_FROM, "a.txt");
 int ti = find_ev(wd_dir, IN_MOVED_TO, "b.txt");
 if(fi >= 0 && ti >= 0 && evs[fi].cookie && evs[fi].cookie == evs[ti].cookie) say("IN-MOVE-OK\n"); else say("IN-MOVE-BAD\n");
 if(find_ev(wd_file, IN_MOVE_SELF, "") >= 0) say("IN-MOVESELF-OK\n"); else say("IN-MOVESELF-BAD\n");
 if(unlink("/wdir/b.txt") != 0){ num("UNLINK-FAIL errno", errno); return 1; }
 nev = 0; drain();
 if(find_ev(wd_dir, IN_DELETE, "b.txt") >= 0) say("IN-DELETE-OK\n"); else say("IN-DELETE-BAD\n");
 if(find_ev(wd_file, IN_DELETE_SELF, "") >= 0) say("IN-DELSELF-OK\n"); else say("IN-DELSELF-BAD\n");
 if(inotify_rm_watch(ifd, wd_dir) == 0) say("IN-RM-OK\n"); else say("IN-RM-BAD\n");
 fd = open("/wdir/c.txt", O_CREAT | O_WRONLY, 0644);
 if(fd >= 0) close(fd);
 nev = 0; drain();
 if(find_ev(wd_dir, IN_CREATE, "c.txt") < 0) say("IN-QUIET-OK\n"); else say("IN-QUIET-BAD\n");
 say("INOPROBE-DONE\n");
 return 0;
}
