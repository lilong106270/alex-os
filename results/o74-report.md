# O68 — P1 第四步：select/pselect6 就绪等待（编号 o74，2026-10-27 收官）

## 结论

**o74 定版 12/12**（两轮全过；同构建回归 o73 15/15、o68 10/10——
epoll 共用就绪判定的改动未影响 servicemanager 的 Looper）。

## 背景

poll/ppoll（O47）与 epoll 早已存在，但 select（23）/pselect6（270）
从未实现——glibc 的许多等待路径（以及直接用 fd_set 的程序）走这条路，
缺失时回 ENOSYS 无降级。本步补齐。

## 实现（lx_dispatch_inner 新增 case 23/270 共用）

- fd_set 三件套（读/写/例外）按 nfds 读入内核缓冲（上限 1024 位），
  先按 Linux 规则校验：任一集合里点名的 fd 未打开（含超出 32 号 fd 表）
  → EBADF。
- 就绪判定复用 lx_fd_readable/lx_fd_writable  预言机；等待循环与
  epoll_wait 同款（net_poll＋thread_yield＋tick 截止），EINTR 用全家
  统一谓词（SIGCHLD 永不构成 EINTR）。
- 超时：timeval（select）/timespec（pselect6）统一换算毫秒；NULL 为无限等
  （内部按截止重查，无假超时返回）；select 回写剩余时间（Linux 行为），
  pselect6 不回写。
- pselect6 信号掩码：第 6 参 bundle 取掩码指针，等待期间换入
  pr->lx_sigmask、返回前恢复——“挂起的 SIGUSR1 在掩码放行后立即 EINTR”
  已实测。
- 例外集：无 OOB/错误源建模，恒回空集（集合本身的 EBADF 校验照常）。

## 顺带修正：普通文件恒就绪

lx_fd_readable/lx_fd_writable 此前对 EP_VFS 一律回 false——这与 Linux
（普通文件 poll/select 恒就绪）不符，epoll 盯普通文件也会误等。
两处都把 EP_VFS 改为恒真；o68（SM Looper 重度 epoll 用户）回归全绿，
确认无副作用。

## 探针 tools/selprobe.c（musl 静态，进 GLIBC 档盘面）
12 项：SEL-TIMEOUT（150ms 实测 100–4000ms 内回 0）、SEL-READY（写后就绪
且 FD_ISSET）、SEL-FILE（普通文件读+写就绪）、SEL-SLEEP（nfds=0 纯睡眠）、
SEL-EBADF、PSEL-TIMEOUT、PSEL-EINTR（掩码放行挂起信号）、DONE/RC0/NO_TRIPLE。

## 诚实边界
- 定时粒度 10ms（tick），与 epoll_wait/poll 现有口径一致。
- pselect 的 EINTR 只回错误码；信号处理函数在进程自身掩码放行后于
  下一 syscall 边界投递（本内核信号只在边界投递的既有约束）。
- select 的“就绪”对 TCP 套接字沿用既有 readable/writable 近似
  （可读＝有数据或可 accept；可写＝已建立连接）。

## 下一步
P1 余项：fallocate、inotify/signalfd 基础、低地址双进程 bug。P1 收官拍 demo-p1.mp4。
