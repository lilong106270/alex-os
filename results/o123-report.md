# o123 — P7 第四步：pty 层（devpts）＋/proc/<pid>/fd＋ttyname 保真

2026-11-04 收官。验收：tools/probe151.c（/p151）客机全项
PASS（31 项 ok、fails=0）；真 program 验收 util-linux
script(1) 3/3——`lxrun /script -qec /p152 /dev/null` 输出
`INPTY-MARK tty=/dev/pts/0 isatty=1`；回归 o87 8/8。

## 主体：pty 对（src/process.c）

- 新 ep kind EP_PTYM=20、EP_PTYS=21；全局 lx_ptys[8] 槽：
  used/unlocked/mrefs/srefs 引用计数＋两条 4096B 环
  （m2s/s2m）＋每槽 termios[36] 与 winsize（两端共享）。
- open 拦截：/dev/ptmx 分配槽；/dev/pts/<n> 须槽在用且
  已 unlock（TIOCSPTLCK），未解锁回 EIO、未用回 ENOENT，
  与 Linux 同。
- ioctl（两端）：TIOCGPTN、TIOCSPTLCK、TCGETS/TCSETS
  （槽 blob，未设置时回 cooked 默认，与控制台同常量）、
  TIOCGWINSZ/TIOCSWINSZ（槽值，默认 24×80）、TIOCSCTTY
  接受、TIOCGPGRP；FIONREAD 计两端环内字节；poll 就绪
  含 pty（环非空或对端已尽）。
- 阻塞读写与 EOF/EIO 规则：slave 读到 master 尽→EOF(0)；
  master 读到 slave 尽→EIO；向无对端写→EIO；EINTR 语
  义同 pipe 款。引用计数接入 ep_release、dup、spawn 拷
  贝、fork dup 四处。**readv/writev 同步加 pty 分支**——
  musl stdio 的 printf 走 writev 不走 write，首跑即栽在
  这里（子进程 banner 回 EBADF）。

## o123b：/proc/<pid>/fd 机器

script 的孩子 ttyname 返回 NULL，根因是 musl/glibc 的
ttyname 都经 /proc/self/fd/<n> readlink 解析，而旧实现
只对 EP_VFS fd 有效。补：合成目录 id 24（fd 目录）、
id 25（fd 符链项）；lx_fd_link_target 按 kind 给目标
（VFS→真实路径、PTYS→/dev/pts/N、PTYM→/dev/ptmx、
PIPE→pipe:[…]、SOCK 类→socket:[…]、MEMFD/EVENTFD 等
→anon_inode 串）；readlink 改通用块（self/<pid>/dev-fd
均可）；open id 25 走跨进程 dup（lx_fork_dup_ep）；
stat-by-path 对 id 25 回符链 stat；/proc/<pid> 目录子
项增 "fd"，getdents 逐个输出目标进程已开 fd 号。

## o123c：ttyname 的 stat 复核（反汇编定罪）

readlink 全过后 ttyname 仍回 NULL（errno=2）。宿主反
汇编 musl ttyname_r 定案：它在 readlink 成功后还要
stat(目标路径)，并比对 st_dev/st_ino 与 fstat(fd) 一
致才认——/dev/pts/0 在 VFS 无此文件，stat 回 ENOENT
即整体失败。修法（规范 ino 制）：PTY 的 fstat 改槽位
规范 ino（slave＝0x50540000＋槽号，master/ptmx＝
0x50541000；st_dev 两边恒 0 天然一致）；stat 路径拦
截 /dev/ptmx 与 /dev/pts/<n>（newfstatat、stat/lstat、
statx 三口径＋statx 的 fd 形式），槽在用才认（ptmx
恒认）。附带探针自伤：ttyname 修好后子进程 banner 变
长（(null)→/dev/pts/0），probe151 的定长读残留尾字
节连环毒化 reply 与 EIO 两项检查——探针改行读后全
过，产品无恙。

## 边界（v1，记名）

- 无行规程：字节双向直通——无 echo、无规范缓冲、无
  ISIG 信号生成、无 ONLCR 换行翻译；termios/winsize
  只存与回读（模式设置程序查验的是这一层）。
- pty 槽上限 8（LX_PTY_MAX）；/dev/pts 目录本身不可
  列（程序按名开即可）；ptmx 的 stat ino 为固定节点
  值，多 master 共享同一 ino（同 /dev/null 口径）。
