# o129：P7 挂账清扫⑥ 写穿硬化清扫 — 收官报告（2026-11-04）

## 结论

清扫完成。LX 分发器里数值范围检查（`lx_range_ok`）通过后仍直接解引用
用户指针的位点已全部挂上 `lx_buf_denied`（PROT_NONE 页作结果/输入
指针一律回 `-EFAULT`，进程存活，内核不再 fault）。验收：探针
probe164 **145 项 PASS、0 FAIL**（含两路 PROT_NONE 编码、全部对照
组），回归 **o87 8/8、6b 12/12** 全绿。补丁脚本
`tools/patch_o129.py`（阶段 1）、`patch_o129b.py`（阶段 2）、
`patch_o129c.py`（2b）、`patch_o129d.py`（2c）、`patch_o129e.py`
（2d）、`patch_o129f.py`（2e），`src/process.c` 中 o129 标记
148 处。

## 机制定案（为什么这一步值得单独立项）

- `lx_buf_denied` 的语义：按当前 prot 真值判定——rsv_prot 优先、
  PTE bit9 标记次之、PTE present 位、VMA maxp 兜底；对全无覆盖
  的页返回 false（不判 denied）。它只防"已知的不可访问页"，
  不替代数值范围检查。
- fault 入口的生死线（o127 已证，o129 第三轮复现）：内核态
  fault 落在低带地址（LX_BAND，musl 静态二进制所在）→
  `user_ctx=false` → **整机 halt**；落在竞技场地址 → 只杀进程。
  本轮第三轮跑死在 fstat 上就是后者：探针进程被杀、ush 报错
  只上屏幕不上串口，串口就此静默，看起来像挂起——这是
  "进程被杀"与"挂起"的鉴别点。
- PROT_NONE 三种编码（o128 定）：lazy rsv（≥1024 页匿名）、
  PTE bit9 标记（mprotect 产生＋o128 起小匿名 fresh mmap）、
  文件/memfd fresh mmap 仍旧编码（残留，见残留节）。探针
  两路都测：fresh PROT_NONE mmap 与 mprotect 转 NONE。

## 清查方法

LX 分发器约 3906–7064 行（case 0 至 default）。三轮清查：
①直接 `(uptr)f->r..` 解引用（47 行）；②本地变量中介（赋值
`(T*)(uptr)f->r..` 后经局部变量读写）；③逐 case 读 body。
`lx_copy_str` 与 `lx_path_precheck` 是全路径 syscall 的咽喉，
已补逐字节 denied(read)——路径类 syscall 因此整体受保。
两套分发器（LX 与原生）共用 case 号，清查中多次被原生分发
器的同号 case 误导定位，改 case 先认准函数名。

## 落地清单

### 阶段 1（94 处标记）：直接解引用位点

lx_copy_str/lx_path_precheck；accept(43)、getsockname(51)、
getpeername(52)、recvfrom(45，数据＋addr 三分支内检）、
sendto(44，数据＋UDP sockaddr＋EP_UNIX 单行）、pread/pwrite
(17/18，方向分流）、readv/writev(19/20，iov 数组＋逐条目）、
ppoll(7，fds＋timespec）、epoll_ctl(233)、signalfd(282)、
timerfd_settime(286)、futex(202，字＋三处 timeout）、
rt_sigprocmask(14)、rt_sigtimedwait(128)、rt_sigpending(127)、
timer_create(222)、sendmsg(46，msghdr＋iov 条目＋cmsghdr＋
cmsg 数据＋逐 iov 数据）、recvmsg(47，msghdr 双向＋iov 条目＋
逐 iov 数据＋cmsghdr 回写＋name 两处）、getresuid/gid
(118/120)、gettimeofday(96)、nanosleep(35)、clock_nanosleep
(230)、sysinfo(99)、getitimer(36)、setitimer(38)、
timerfd_gettime(287)、timer_gettime(224)、timer_settime(223)、
socketpair(53)、connect(42，顶部）、bind(49，NL 分支）、
getdents64(217)、stat(4/6)、fstat(5/262，路径形态）、
statx(332)、openat2(437)、ioctl(16，TCGETS/TCSETS/
TIOCGWINSZ/TIOCSWINSZ/TIOCGPGRP/FIONBIO/FIONREAD/TIOCOUTQ/
SIOCATMARK/SIOCGIFCONF/SIOC* ifreq，见下"顺序 bug"）。

### 阶段 2（本地变量中介位点＋顺序修正）

select/pselect6(23/270，三组 fd_set 入读＋出写双向、timeout
双向、pselect6 bundle＋其 sigset）；futimens(261)、
utimensat(280) 的 times；rt_sigaction(13) 双向；sigaltstack
(131) 双向；capget(125)；pipe(22)；time(201)；
sched_getaffinity(123/204)；sched_getparam(149)；
arch_prctl GET_FS(158)；getsockopt(55)；wait4(61)；
getrusage(98)；uname(63)；epoll_wait(232/281)；clone3(435，
见下）；execve(59，argv/envp 数组逐条目检查）；getrlimit/
setrlimit/prlimit64(97/160/302)；readlink/readlinkat
(89/267，三处写分支）；bind(49，UX/TCP/UDP 分支顶部）；
clone 的 PARENT/CHILD_SETTID 写点；ctid 退出清除三处
（o52 已证安全的路径仍会在 PROT_NONE 页上 fault）。

**阶段 1 顺序 bug（自查发现，已修）**：ioctl 补丁曾把检查追加
在锚点之后——TIOCGPTN（写 4）与 TIOCSPTLCK（读 4）的锚点
把解引用行本身包含在内，检查落在解引用之后＝实际未防护。
已改为解引用之前插入。另：connect(42) 的顶部检查移到了
EP_UNIX/EP_NL 无读分支之后，避免对本不读地址的分支过判。

**clone3 附带定罪**：范围检查只覆盖 min(size,88)，但尾检
循环读 [88, size)（上限 4096）无任何范围检查。已改为全
size 范围＋denied(read, size)。

### 2b：条件跳过必须改成立即回 EFAULT

getsockopt(55)、capget(125)、wait4(61)、getrusage(98) 原先
是"指针非法就静默跳过写回、仍返回成功"——Linux 对坏指针
回 EFAULT。已改为 present-but-denied 时立即回 -14（NULL
指针的原有语义不动：wait4 的 NULL status/rusage 仍合法）。

### 2c：futex 超时与睡眠 rem 写

- futex WAIT/WAIT_BITSET 的 timeout 是条件跳过：指针非法
  时 deadline 保持默认无限长，等待永不醒——probe164 第一
  轮在此挂满 600s 预算。已改为入口立即回 EFAULT。
- nanosleep(35)/clock_nanosleep(230) 的中断 rem 写同款
  条件跳过：中断时非法 rem 指针被静默吞掉、回 -EINTR，
  Linux 回 EFAULT。已改为中断路径立即回 EFAULT。

### 2d：套接字地址指针（第二轮探针挖出）

- recvfrom 在 EP_UNIX（socketpair）分支完全忽略 addr：
  addr=none 时返回 2（成功）还把数据消费掉，致使后续
  对照 recvfrom 因空缓冲永久阻塞——第二轮的"挂起"根因
  在此，不在 recvfrom 本身。已在读队列前加 addr/addrlen
  检查（110 字节 sockaddr_un 口径）。
- recvmsg 的 msg_name 写是条件跳过：已在 case 入口统一
  检查（nameva＋namelen 全长）。
- sendmsg/sendto 走 AF_UNIX 地址时经 `ux_parse_addr` 直接
  读 sockaddr（它只做数值范围检查）：已在两个调用点前加
  denied(read) 检查。bind/connect 的 UX 分支已有顶部检查
  覆盖，不重复加。

### 2e：第三轮杀手＋复扫（fstat fd 形态）

- **fstat 的 fd 形态分支只有数值检查**：144 字节 statbuf
  写点没有 denied 检查，probe164 第三轮死于此（竞技场
  地址 fault → 进程被杀 → 串口静默 → 看似挂起）。已补
  denied(write,144)。stat/lstat(4/6) 与 statx(332) 的写点
  复查均已防护。
- 复扫全部"纯数值检查行＋后续直接解引用"模式，另定罪
  四处：getcwd(79，n+1 字节写）、rt_sigsuspend(130，8 字
  节掩码读）、statfs/fstatfs(137/138，lx_fill_statfs 直写
  120 字节）、fcntl SETOWN_EX/GETOWN_EX(15/16，8 字节参
  数读写）、getrandom(318，len 字节写）。已全部补齐。
- 复扫确认安全（不改）：经 `proc_va_ptr` 翻译的路径
  （NULL 即 EFAULT）、mremap（页表操作无直接解引用）、
  poll 的 fds（本实现只读不回写 revents）、setsockopt(54，
  直接回 0 无解引用）、kill 族（siginfo 载荷不携带）。

## 探针五轮实录（probe164，tools/probe164.c）

- 第一轮：futex-timeout 挂满 600s；另两项期望值本身错了——
  未中断的 nanosleep 不碰 rem（Linux 同款回 0）、无挂起
  信号的 sigtimedwait 不写 siginfo（Linux 同款回 EAGAIN）。
- 第二轮：recvfrom-addr 静默成功并消费数据致后续阻塞；
  nanosleep 中断未发生——探针用 libc signal() 装的
  SIGALRM 处理函数自带 SA_RESTART，睡眠合法续跑（实现
  行为正确，探针改用 flags=0 的 sigaction 后通过）。
- 第三轮：fstat fd 形态写穿杀进程（见 2e），此前 0 FAIL。
- 第四轮：全绿 145 PASS，唯 signalfd 一项 SKIP——建 fd
  那步的掩码已被早先的 sigpending 对照改写。
- 第五轮：signalfd 仍 SKIP——客机 signalfd 实现把 rdx 当
  掩码长度要求恒等于 8（真 signalfd 的 rdx 是 flags），
  属既有实现口径差异，不在本步改动范围；探针按其口径
  传 8 后通过。**最终：145 PASS、0 FAIL、P164 DONE。**
- 探针结构：fresh PROT_NONE mmap（o128 标记编码）与
  mprotect 转 NONE（bit9 编码）双路缓冲；每项配合法缓冲
  对照；execve 收尾用跨页 argv 数组（数组尾落在 PROT_NONE
  页）重执行自身 phase2，验证数组逐条目检查。

## 回归

最终二进制：o87 8/8、6b 12/12 全绿。

## 残留与记名（不在本步）

- 文件/memfd 背景的 fresh PROT_NONE mmap 仍用旧编码
  （o128 记名未变；本步探针的 PROT_NONE 页均走匿名路，
  不覆盖该编码）。
- copy_user_str（原生分发器路径）无 proc 上下文，不在
  LX 清扫范围内。
- signalfd 的 rdx==8 口径差异（真 signalfd 传 flags）：
  既有实现行为，留后续独立小项，不在本步改。
- sendto 的 UX 数据报分支 addr 检查已落码但未探针覆盖
  （需未连接的数据报对端；与已探针的 sendmsg 同款一
  行检查）。
- prlimit64 与 getrlimit/setrlimit 共用同一写点（已探针
  getrlimit 覆盖）。
- sb 字段错位（incompat 读写在 sb+100 而非 96）：仍为
  后续独立小项。
- lease-break-time 仅变量驱动（o128 记名未变）。

## 下一步候选

P7 差距清单余项：权限属主执法、路径 128 上限、FIFO
阻塞 open、pidfd（o126 边界）、时钟同族余项、信号/睡眠
细节、mmap 族余项、sb 字段错位小项。
