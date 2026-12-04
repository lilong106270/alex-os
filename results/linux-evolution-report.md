# LongOS 4.19 — 类 Linux 演进阶段报告（L1–L3）

日期：2026-10-20 夜（接续《系统完成报告》《图形界面阶段报告》）
证据截屏：`results/ush-desktop.png`（顶栏 threads 4；tty 面板里用户 shell 跑 cat 读文件）
全量 diff：`results/longos419-full.diff`（40 文件，2205 行）

## 用户指令
"继续做下去，最终像 linux 系统一样"——按进程模型、系统调用、用户态 shell 三步演进，每步探针验证、官方验收保持全绿。

## L1 进程一等公民
- **L1a 异常隔离**：isr.S 新增 QE 桩（带 CPU 错误码的 #GP 13 / #PF 14），idt 补异常门，fault_dispatch：故障属用户上下文（cs=0x1B，或当前是进程线程且 CR2 落在用户窗口）就只杀该进程（退出码 1000+向量），否则按内核故障挂起。演示程序 BAD.ELF 故意踩未映射页：串口实测 `vec=0000000E cr2=0004000008000000 cs=0000001B`，进程被杀、shell 存活、storagetest 照常 PASS。
- **L1b 进程线程化**：调度器 TCB 增加 cr3/wake_at/exit_code；切换时按线程加载 CR3（内核线程用内核页表）；`thread_create_frame` 用调用方给的 22 字帧建线程——进程的首帧就是 ring3 入口帧，第一次切换直接 iretq 进用户态（switch_exit 里顺带清 LDTR，否则 OVMF 残留选择子会让跨特权 iretq #GP）。process.c 重写为进程表：process_spawn（ELF 加载＋建线程）、process_wait（回收＋释放页表帧）、process_run 保留为 spawn+wait 的兼容垫片。sched_collect 时把僵尸线程从轮转链摘除，防槽位复用时链损坏。内核 shell 新增 `spawn <elf>`（后台）与 `wait`；ps 直接能看到进程线程。探针 spawn：两个后台 BAD 进程各自独立 fault 被杀（BG_FAULTS: 2），shell 无恙。

## L2 系统调用补齐（共 11 个）
0 exit、1 write（fd 1/2=tty、≥3=文件）、2 read_key、3 ticks、4 open、5 read（fd 0=键盘、≥3=文件）、6 close、7 getpid、8 sleep、9 yield、10 spawn、11 wait（非阻塞回收，运行中返回 −2）。
- 每进程 fd 表（用户 fd=槽位+3）；open 只放行 access＋CREAT/TRUNC/APPEND 标志位；路径/缓冲区逐段做用户窗口校验，野指针写会触发 L1a 的按 CR2 击杀，不伤内核。
- sleep/yield 在中断帧上停车/让出，靠调度器重放保存帧恢复——返回值预先写进帧的 rax（和 exit 同一套机制）。
- **argv**：入口改为 System V 约定（rdi=argc、rsi=argv），spawn 在内核里把参数串拆词、写到用户栈顶并建指针数组。两个新用户程序验证：**cat**（open/read/write/close 读文件，探针 USER_CAT_OK）、**spin**（getpid+sleep 后台自走 6 步、步进精确 50 tick、退出码 7）。

## L3 用户态 shell
- **sh**（user/sh.c，-Os 后 3464 字节）：完全跑在 ring 3——read_key 读行（退格可用，tty 层补了 \b 处理）、内置 help/echo/exit/wait、其余行当程序跑（裸名自动解析为 /NAME.ELF、尾随 & 后台）。靠两个新 syscall（spawn/wait）启动并回收其它 ELF。
- 键盘**焦点**机制：内核 shell 命令 `ush` 用内嵌镜像直接 spawn 出 sh 并把键盘交给它（input_dev 在焦点为用户时不再抢按键）；sh 退出后内核 shell 的 poll 察觉僵尸、回收并打一行 "ush exited, code N"，焦点自动归还。探针 ush 四项全绿：横幅、ush 内 cat 读文件、echo 内置、exit 后内核 shell 的 storagetest 恢复工作。

## 验收（最终构建，全绿）
官方两段式 NVMe 持久化 PASS；宿主机 4/4；探针 ring3（6 项）、fault（5 项）、spawn（BG 2＋shell 存活）、user（cat＋spin 6 步）、ush（4 项）、battery（22 命令＋双见证）、mouse（两次移动量 301,202 与 100,100 复现）。

## 已知边界
1. **fs 写偏移 bug（原有代码）**：同一文件写过 2048 字节后，再次 write（偏移>0）必失败——instrument 实测第一块 2048 成功、第二块立即报错。后果：磁盘上可靠写出的文件上限约 2KB，mkbin 因此只写 ≤2KB 的四个 ELF；ush 走内嵌镜像不受影响。修它需要动 fat32/WAL 写路径，未在本阶段冒这个险。
2. 进程上限：线程总数 8（含 idle/shell/beat），并发进程最多 5 个；僵尸栈回收是单槽 reap_pending，两个进程同刻退出会漏回收一个 32KB 栈（不崩、只漏）。
3. spawn syscall 用一块 256KB 静态缓冲读 ELF，两个进程同时 spawn 会互相踩（当前只有交互式 shell 在 spawn，未触发）。
4. ush 的 cwd 是内核全局的（sh 里相对路径与内核 shell 共享当前目录）；sh 没有管道/重定向；wait 是轮询式（3 tick 一查）。
5. 异常隔离只接管 13/14；#UD 等会以 #GP 形式被 13 号门接住（cs=1B 时同样击杀进程，已覆盖常见崩法）。
