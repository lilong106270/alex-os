# o111 报告 — 命名 AF_UNIX 流套接字字节流＋睡眠冻结围捕（P6b 第一步，O106）

日期：2026-11-03。结论：**收官**。probe140 验收 **5/5**，probe144 三模式
**10/10**，回归抽查 o106 **6/6**、o110 **11/11**。全部 o111 诊断插桩已拆净
（grep 零残留），最终构建 BOOTX64.EFI 5,122,560 B。

## 起因

o110 首跑发现：命名套接字传 fd 成功、同连接纯字节信令哑火
（socketpair 正常）。围捕中挖出两个真 bug、澄清一个假挂点。

## 真 bug 1：睡眠者掉进关中断 hlt，整颗 CPU 永久死亡

机制（实证定版，非推测）：

- 睡眠一律 1 tick 切片＋全局 tick_count 截止循环（nanosleep /
  poll / wait4 / recvfrom 同款）。
- 睡眠者的 1 tick 截止可在拣选前过期（BSP 唤醒扫描先把 state 3→1；
  HPET resync 前跳 tick_count 会放大这个窗口），于是拣选返回
  `nxt==cur`（"继续跑"，非 yield 分支），sched_common 正常返回。
- sched_sleep_frame 尾部是 `for(;;) hlt` 死代码（设计假设永不返回）；
  int 0x32 走中断门、全程 IF=0——线程落进 hlt 死循环，该 CPU 再也
  收不到中断，永久死亡。父（wait4 循环）与子（nanosleep 循环）谁先
  抽中谁死，故 V1 过、V2 挂、M1 偶过。
- 证据链：计数器定格形态（st=1、on_cpu=me、slp=wok、pick 冻结）＋
  监视器三抓（冻结 CPU 不固定、RIP 恒落 sched_sleep_frame 尾部 hlt、
  RFL=0x006 IF=0、HLT=1、其余 CPU 正常）＋saved 帧为正常睡眠帧。

修复（sched.c）：sched_sleep_frame 不再落 hlt，sched_common 返回后直接
return——全部 thread_sleep_ticks 调用方都在截止时间/条件上循环，假唤醒
无害、未到截止会重新睡。改动点唯一，不动拣选逻辑。

## 真 bug 2：阻塞 send/write 遇 4K 环满直接 EAGAIN

命名流连接骑 upair 字节环（4096B/向）；sendto/write 的 EP_UNIX 支路
单发 upair_write，环满回 -11 且阻塞 fd 不等待。实证：5000B 发送只进
4096，第二笔 EAGAIN，对端排空后仍只收 4096/5000。

修复（process.c，新增 `lx_upair_write_all`）：阻塞 fd 上按 recvfrom /
sendmsg 同款模式重试余量（net_poll＋thread_sleep_ticks(1)＋
lx_eintr_pending；部分写后信号返回已写字节数；非阻塞与 MSG_DONTWAIT
保持单发语义）。落点三处：LX write、sendto EP_UNIX 支路、sendto 首发
（connect 后写）。sendmsg 原有同款循环不动。

## 假挂点：V3 "wait4 不返回"实为串口撕碎，不是内核挂死

V3（父先 waitpid、子 12s 后退出）连续"失败"时，插桩证明链条全通：

- wait4 正常返回（扫描转储→HWM→tail→ret 打印齐全）；
- 投递循环正常（SIGCHLD pend=0x10000 到达、默认忽略清除、done 打印）；
- 父进程正常退出（ush runpath rc=0 code=0）；
- 唯独 "P144 V3 DONE OK" 在串口日志里从未整行出现。

根因：V3 的 DONE 打印与子进程退出打印在时间上必然重合；用户 tty 写
逐字节无锁、内核串口打印按行持锁，SMP 下两者互相撕碎，harness 子串
搜索不到。探针侧修正：mode 3 在 DONE 前静置 2s，等串口安静再打印，
标记落整后 M3 通过。遗留（不在 o111 范围、单独待办）：控制台写路径
跨缓冲加锁，让用户打印与内核打印不再互撕。

另：probe140 首跑的内核 #GP 停机在修复后各轮均未再复现，记为未复现、
不归因（不冒充已修）。

## 验收（-smp 4，干净内核、无插桩）

- probe140（命名套接字双向字节流＋传 fd）：**5/5**——S1/S2 单字节、
  S3 5000B 大包整收、S4 fd-then-bytes、无三重故障。
- probe144（wait4 时序三变体）：**10/10**——V1 子先退父后等、V2 父先
  等子后退、V3 父切片等＋发送＋waitpid（加 2s 静置窗口）。
- 回归抽查：o106（SCM_RIGHTS/memfd，probe133）**6/6**；o110（像素
  呈现，probe139）**11/11**。

## 下一步

P6b 本体：自研 Wayland 最小合成器（跑在已验明的命名 Unix 流套接字
字节流＋SCM_RIGHTS 传 fd 之上）。
