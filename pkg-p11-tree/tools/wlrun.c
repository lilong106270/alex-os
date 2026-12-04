/* wlrun - P6b step 6 launcher: fork the standalone compositor
 * (/wlcomp), wait for its /wayland-0 socket to appear, then exec
 * the real client named by argv[1..]. Exits with the client's
 * exit code once both children are reaped (the compositor exits
 * on its own when the client disconnects). */
#define _GNU_SOURCE
#include <stdio.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <stdlib.h>

int main(int argc, char** argv){
  if(argc < 2){ printf("WLrun: usage: wlrun <client> [args...]\n"); fflush(stdout); return 2; }
  unlink("/wayland-0");
  pid_t comp = fork();
  if(comp == 0){ execl("/wlcomp", "wlcomp", (char*)0); _exit(127); }
  int ok = 0;
  for(int i = 0; i < 100 && !ok; i++){
    struct stat st;
    if(stat("/wayland-0", &st) == 0) ok = 1;
    else usleep(50000);
  }
  if(!ok){ printf("WLrun: compositor socket never appeared\n"); fflush(stdout); return 1; }
  pid_t cli = fork();
  if(cli == 0){
    /* session environment for real toolkit clients (step 6b) */
    setenv("XDG_RUNTIME_DIR", "/", 1);
    setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    setenv("GDK_BACKEND", "wayland", 1);
    setenv("QT_QPA_PLATFORM", "wayland", 1);   /* o114: step 6c */
    setenv("QT_WAYLAND_CLIENT_BUFFER_INTEGRATION", "wayland-shm", 1);
    /* o114: wlcomp is wl_shm-only - Qt defaults to wayland-egl and
       dies on buffer creation when the egl integration plugin is
       absent (guest log: "Failed to load client buffer integration").
       The shm integration is built into QtWaylandClient itself. */
    setenv("HOME", "/", 1);
    setenv("NO_AT_BRIDGE", "1", 1);
    execv(argv[1], &argv[1]); _exit(127);
  }
  int status = 0;
  waitpid(cli, &status, 0);
  int cstatus = 0;
  /* compositor should exit on EOF; give it a moment, then reap */
  for(int i = 0; i < 20; i++){
    pid_t r = waitpid(comp, &cstatus, WNOHANG);
    if(r == comp) break;
    usleep(100000);
  }
  waitpid(comp, &cstatus, 0);
  if(WIFEXITED(status)) return WEXITSTATUS(status);
  return 1;
}
