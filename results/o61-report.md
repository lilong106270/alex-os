# O61 报告 — 安卓路线 A-4：作业控制与信号投递（里程碑 O57）

**结论：o61 验收 6/6 PASS（2026-10-26）。** bionic 程序的信号从"O48 只登记不投递"
变为真投递：handler 以 Linux 语义的信号帧进入、经 restorer + rt_sigreturn 恢复；
kill 按 pid/进程组真投；tty 行规程键产生信号；进程组与 /dev/tty 补齐。

## 验收设计（tools/qemu_o61_test.py，Android 盘同 o59/o60）

交互式 mksh 会话，四段实录（results/o61-serial.log）：

```
$ trap 'echo A4-TRAP-$((6*7))' INT   ← 登记 SIGINT handler
$ read X                             ← shell 堵在 tty 读里
A4-TRAP-42                           ← 主机发 ^C：信号帧投递→handler 执行；
                                       被堵的 read 以 EINTR 返回，trap 当场触发
$ echo A4-ALIVE-$((1+1))
A4-ALIVE-2                           ← sigreturn 整帧恢复，shell 完好
$ kill -USR1 $$                      ← 默认动作终止（交互 shell 按设计忽略 TERM，
[LX] killed by signal 0000000A          故用默认终止集内的 USR1 验）
[LX] runpath rc=00000000 code=0000008A   ← 128+10
```

防伪：标记串由 shell 算术生成（键入流里只有公式，没有结果串）。

## 实现（全部在 src/process.c）

- **信号帧投递**：lx_dispatch 改为包装器（inner 跑原分发）：返回用户前检查
  lx_sigpend & ~lx_sigmask 的最低位信号。handler 存在时，把当前 frame 与
  旧掩码存入进程内暂存栈（上限 4 层），在用户栈上构造 640B 框架（前 128B
  siginfo（si_signo/si_code）、ucontext（uc_sigmask + gregs 按 gregset 序）），
  栈顶放 restorer 地址模拟"被信号打断的调用点"；rip=handler、rdi=signo、
  rsi=&siginfo、rdx=&ucontext。SIGKILL 不可屏蔽/忽略；默认终止集 exit
  128+sig（途中打 [LX] killed by signal <hex>）；默认忽略/停止集之外其余
  默认动作按终止处理。
- **rt_sigreturn(15)**：从暂存栈整帧恢复寄存器与掩码，系统调用结果
  （如 EINTR 的 -4）随 frame 恢复，不被 handler 污染。
- **rt_sigaction(13)**：改存全量（handler/flags/restorer/sa_mask），oact 回读全量。
- **kill(62)/tkill(200)/tgkill(234) 重写**：按 pid/组（0=本组、-1=全部、
  <-1=组号）投递置 pending；旧实现忽略 pid 参数、无 handler 时直接终止
  调用者——已废。进程自杀式退出改由投递层默认动作完成。
- **进程组**：proc_t 新增 lx_pgid/lx_sid（spawn 时 =tid）；setsid(112)、
  setpgid(109)、getpgid、getsid(124) 实现；**顺带纠正 O59 的号码错误**：
  当年把串口十六进制 0x79 误读成十进制 79，把 getpgid 的应答错放 case 121
  蒙混过关——getcwd 本在 case 79 已有实现，本次 121 归还 getpgid。
- **/dev/tty、/dev/console**：open 时直接分配 EP_TTY fd（owned 标记走 tty
  读写路径）；TIOCGPGRP/TIOCSPGRP 应答（fg 组 = 本进程组）。
- **行规程信号**：lx_kbd_fill（tty 阻塞读）在字节 ^C/^\/^Z 时 raise
  SIGINT/SIGQUIT/SIGTSTP 并使读返回 EINTR——等待循环与排空循环两处都查
  可投递信号。mksh 启动的 "No controlling tty" 警告随 /dev/tty 补齐消失。

## 途中修的两个真 bug（与信号无关，但都是实锤）

1. **key_ascii 从不映射 Ctrl**：Ctrl+C 一直以普通字母 'c' 抵达任何读者——
   首跑 o61 时 ^C 被 read 当数据吞掉、trap 永不触发，由此定位。现
   (m&0x11) 时字母→控制码 1..26，^[ / ^\ / ^] 一并。四处 key_ascii 消费者
   （原生 read_key、lx read/readv）共同受益。
2. **o61 首跑的 TRAP_DELIVERED 假阳性**：第一版标记串 A4-TRAPPED 直接出现
   在键入的 trap 命令回显里——验收方法论教训，已改算术拼接生成。

## 回归

- o38/o48/o59/o60 rc 全 0（o59 4/4、o60 6/6 不变）。
- o54 rc=1、19/20 两次，失败项轮换（CLIENT2_UP、GEPH_START 各一次）——
  该套件本就时序敏感（20MB 级 Geph 冷启 + 本日机器多次换代/高负载），
  且两次都跑通了 Geph 启停全程，判时序假阴性，非 A-4 回归；如实记录。

## 诚实边界

- SIGSTOP/SIGTSTP 的默认"停止"动作未实现（按忽略处理）；进程无父子关系
  追踪，SIGCHLD 不自动产生，wait4 只对 supervisor 的 spawn 句柄成立。
- fork/execve 仍未实现：sh 跑外部命令仍不可（下一层缺口，本项不含）。
- SA_RESTART 未建模（被打断的系统调用一律返回 EINTR；bionic/mksh 均可
  正确应对）；si_pid/si_uid 恒 0；嵌套信号上限 4 层，超限留 pending。
- 信号只在系统调用边界投递（阻塞点均有快路径）——纯计算用户代码里的
  信号要等到下一次系统调用，交互场景无感，实时信号语义不达标。
