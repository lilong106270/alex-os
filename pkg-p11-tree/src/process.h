#ifndef PROCESS_H
#define PROCESS_H
#include "types.h"
#include "interrupt.h"
/* Ring-3 user processes: ELF64 loader + int 0x80 syscall gate.
   A process is its own sched thread with a private page table at
   USER_BASE (kernel mappings shared): it runs preemptively, can be
   spawned in the background, faults kill only the process.
   Entry ABI: _start(argc in rdi, argv in rsi) (System V); argv is a
   NULL-terminated array of strings built on the user stack.
   Syscalls (number in rax, args rcx/rdx/rsi, result in rax):
     0 exit(code=rcx)
     1 write(fd=rcx: 1/2 tty, >=3 file, buf=rdx, len=rsi) -> bytes
     2 read_key() -> ascii code, or 0 if no key pending
     3 ticks() -> scheduler timer tick count
     4 open(path=rdx, flags=rsi) -> fd >= 3 or -1
     5 read(fd=rcx: 0 keyboard, >=3 file, buf=rdx, len=rsi) -> bytes
     6 close(fd=rcx)
     7 getpid() -> tid
     8 sleep(ticks=rcx)
     9 yield()
*/
/* Spawn a user process from an ELF image; returns its thread id (tid)
   or a negative load error. args is a space-separated string whose
   tokens become the process's argv (first token conventionally the
   program path). The process runs preemptively alongside everything
   else; collect it with process_wait. */
int process_spawn(const u8* img, u64 len, const char* name, const char* args);
int process_spawn_env(const u8* img, u64 len, const char* name, const char* args, const char* env);
int process_spawn_detached(const u8* img, u64 len, const char* name, const char* args);
int process_spawn_detached_path(const char* path, const char* name, const char* args);
void process_reap_detached(void);
int process_wait(int tid, int* code_out);         /* 0 ok, code via out */
int process_run_ex(const u8* img, u64 len, const char* args, int* exit_out);
int process_run(const u8* img, u64 len, int* exit_out);
int process_spawn_linux(const u8* img, u64 len, const char* name, const char* args);
int process_run_linux(const u8* img, u64 len, int* code_out);
int process_run_linux_args(const u8* img, u64 len, const char* args, int* code_out);
int process_run_linux_path(const char* apath, const char* args, int* code_out);   /* spawn + wait; exit code 1000+vector means killed by that fault */
int process_spawn_linux_path(const char* apath, const char* args);   /* O52: spawn only; returns main tid, collect with process_wait */
int process_spawn_linux_path_owned(const char* apath, const char* args);   /* o147: as above, plus wait-ownership against the orphan sweep */
void process_wait_disown(int tid);                                          /* o147: release wait-ownership after collecting */
bool process_kill_linux(int tid, int code);                          /* O52: terminate an lx process group by main tid */
void syscall_dispatch(frame* f);
void fault_dispatch(frame* f);                            /* #GP/#PF: kill the user process, or halt on a kernel fault */
#endif
