# O60 报告 — 安卓路线 A-3：tty 交互语义（2026-10-26）

## 结论

交互式 bionic mksh 在 Alex OS 里真正可用：验收 **o60 6/6 PASS**
（首跑即过，整轮 72 秒）。串口实录：

```
$ echo A3-SH-$((40+2))
A3-SH-42
$ cd /sys"tem"/bin
$ pwd
/system/bin
$ exit            → runpath rc=0 code=0
```

防伪：`A3-SH-42` 只可能由 shell 求值产生；`cd` 目标用引号拼接，
键入流里不出现连续的 `/system/bin`，`pwd` 输出不可能由回显冒充。

## 改动（全在 process.c）

1. **键盘读阻塞**（`lx_kbd_fill`）：lx 的 read/readv 命中 EP_KBD 时
   先排空队列；空且 fd 非 O_NONBLOCK 时按 futex 同款协作等待
   （net_poll＋thread_yield）等键，不再返回 0。此前的"立即 EOF"
   让 mksh 一启动就读完 stdin 退出（o59b 探针 4/5 的根因）。
2. **TCGETS/TCSETS**：KBD/TTY 类 fd 的 TCGETS 返回一份正规模
   termios（36B asm-generic 布局：BRKINT|ICRNL|IXON、OPOST|ONLCR、
   CS8|CREAD|HUPCL、ISIG|ICANON|ECHO|ECHOE、VMIN=1 等），
   isatty() 转正，sh 进交互模式并打 `$` 提示符；TCSETS[W/F]
   接受（模式切换不建模，我们的读路径本就是整行投递）。
   其他 fd 的 TCGETS 仍 ENOTTY。poll 就绪位 KBD/TTY 本已常真。

## 回归

o38/o48 rc=0、o59 4/4、o54 20/20——阻塞读未影响 busybox、
动态 musl 与 Geph（均不从 stdin 读）。

## 诚实边界

- mksh 自报 `No controlling tty: open /dev/tty failed … won't
  have full job control`：/dev/tty、setsid、TIOCSPGRP 与前台
  进程组未铺，Ctrl-C/Ctrl-Z 的信号投递也未做（信号仍只登记不
  投递）——作业控制是后续议题，不影响命令交互本体。
- termios 模式不建模：TCSETS 写入不改变读行为（无 raw/cooked
  区分、无回显控制）；全屏 curses 类程序未验。
- 键盘队列是全局单队列：前台 lx 进程读走按键的约定靠 ush
  阻塞等待＋kbd_focus_user 维持；两个 lx 进程同时抢 stdin 未定义。
