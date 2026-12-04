#pragma once
/* o147: svc - a small native service manager for LX programs.
   Config: /etc/services.txt, one service per line:
     name ; cmdline ; policy      (policy: never|on-failure|always)
   A manager kernel thread loads the config once the filesystem
   is up; each running service gets a waiter thread that spawns
   it (O52 spawn/wait/kill supervisor plumbing), logs lifecycle
   to serial ([SVC] ...) and applies the restart policy. */
void svc_thread_fn(void* arg);
/* Render the status table (one line per service) into buf.
   Returns bytes written (not NUL-counted). */
int svc_status_text(char* buf, int cap);
/* verb: "start" | "stop" | "restart"; name: service name.
   Returns 0 ok, -1 unknown service, -2 unknown verb. */
int svc_control(const char* verb, const char* name);
