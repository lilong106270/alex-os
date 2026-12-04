# P1 收官报告 — 地基补全＋glibc 动态首跑（2026-10-27）

## 阶段结论

**P1 全部七步收官。** 路线图 P1 出口标准（动态 glibc hello＋coreutils
ls/cat/cp 跑通）达成且远超：一个未改装的 Ubuntu 24.04 glibc 程序
集合已能在 Alex OS 上按标准布局运行，P1 清单内的地基 syscall 全部
补齐，并顺带关闭了一个长期内核硬停（#GP）与一个面广的 stat 语义
错误（ino 每次现编）。

演示视频（真屏幕实录，55 秒）：`results/demo-p1.mp4`——开机解锁、
终端里 lxrun 跑 ls -1 / cat / cp / cat 回读，全部 exit 0、输出正确。
录制脚本 `tools/demo_p1.py`（验收同款脚本化键鼠＋周期 screendump）。

## 七步清单

| 步 | 里程碑/编号 | 内容 | 定版 |
|---|---|---|---|
| 1 | O65 / o71 | getdents64；真 glibc 2.39 动态链接首跑（GLIBC-HELLO-42）；**#GP 关闭**（syscall 栈 16KB→64KB＋金丝雀＋高水位） | 11/11 |
| 2 | O66 / o72 | 标准 glibc 根布局（/lib64＋/lib/x86_64-linux-gnu＋/usr/bin）；未改装 coreutils ls/cat/cp 跑通；修 vfs st_ino 为路径稳定哈希 | 10/10 |
| 3 | O67 / o73 | memfd_create＋封印基础；renameat/renameat2＋目录 fd 解析；/proc/self/status 合成 | 15/15 |
| 4 | O68 / o74 | select/pselect6（掩码切换＋EINTR＋剩余时间回写）；普通文件就绪判定修正 | 12/12 |
| 5 | O69 / o75 | fallocate（mode 0/KEEP_SIZE，其余如实 EOPNOTSUPP）；signalfd/signalfd4 | 12/12 |
| 6 | O70 / o76 | inotify 基础（路径监视、改名 cookie 配对、MOVE_SELF 跟随、DELETE_SELF、ONESHOT、Q_OVERFLOW） | 16/16 |
| 7 | O71 / o77+o77b | 双低地址 ET_EXEC 进程互扰**结案**：fork+exec 与纯 fork 两拓扑均不复现，判定被 A-7 页表深拷贝重写顺带治愈，探针转常驻回归 | 13/13＋8/8 |

每步均两轮定版＋邻近回归（o64 fork/exec、o68 Binder/SM、o71/o72/
o73/o74/o75 在最终树上全绿）。

## 期间修掉的面广真 bug（P1 的隐形收益）

1. **#GP 硬停**：16KB syscall 栈被 execve 装载链用满 16.6KB，溢出
   踩坏相邻父 shell 的 sigsuspend 帧尾——64KB 栈＋金丝雀＋[HWM] 常驻。
2. **execve 继承父进程 brk 基线**：子进程堆基线错位，glibc 首跑即死。
3. **fd 槽位复用不清零**：上一个目录枚举游标带进下一个 fd。
4. **st_ino 每次 stat 现编**：cp 报“replaced while being copied”
   拒复制——改路径 FNV-1a 稳定哈希（改名变 ino，同 vfat 语义）。
5. **普通文件就绪判定恒 false**：epoll/select 盯普通文件会误等。

## 诚实边界（带进 P2 的清单）

- FAT 写路径新文件仍是 8.3 大写名；getdents 的 d_ino 与 stat ino
  口径未统一；rename 改名变 ino——**P2 文件系统语义层**的头号议题
  （ext2 驱动 vs FAT 覆盖层，开工前二选一）。
- memfd 的 mmap 是拷贝入不回写；signalfd 挂起不排队、ssi_pid=0；
  inotify 按路径非 inode、无 IN_ACCESS；fallocate 无真簇预留；
  capget 仍为浅实现（P4 真实现）；ptrace//proc/<pid>/{fd,task}
  未做（ART 续推关口，不在 Linux 程序目标关键路径）。
- GUI 终端把 ls 的制表符列间隔渲染成“?”（显示层小疣，串口口径
  输出干净）；不影响程序语义，留待桌面打磨时处理。

## 下一阶段

P2 文件系统语义层：先做 ext2 驱动 vs FAT 覆盖层的方案定案，
出口＝bash 交互＋coreutils 全套冒烟 ≥90%。
