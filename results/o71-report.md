# P1 第一步报告（里程碑 O65，验收编号 o71）

日期：2026-10-27。探针：`tools/qemu_o71_test.py`（盘面 GLIBC＋PROPS＋LD）：musl 静态 `dentsprobe` 以原始 getdents64 枚举 /system、/system/bin、/；宿主 gcc 动态链接的 `ghello`（PT_INTERP 指向盘内 ldx.so）跑真 glibc 2.39。定版：**干净构建 o71 连跑 3 轮 11/11，回归 o64 7/7、o61 6/6、o68 10/10 全绿。**

## 达成的两件事

1. **getdents64（217）完整实现**：EP_VFS 目录 fd 按索引枚举（游标存 ep.pipe），linux_dirent64 结构（ino 伪造 idx+2、d_off=idx+1、reclen 8 对齐、d_type 目录 4/文件 8）；根目录走扁平表、磁盘子目录走 fat32/exfat_list_dir（含 . 与 ..，宿主逐项对拍）；缓冲装不下时已装>0 回已装字节、为 0 回 -EINVAL；lseek(8) 对目录 fd 重置枚举游标（回绕复读验收通过）；EP_SYNTH 合成目录回 stat/cmdline/maps 三条。
2. **真 glibc 动态链接首跑**：盘内 /system/lib64/ldx.so（宿主 ld-linux）＋libc.so.6（宿主 glibc 2.39），ghello 经 PT_INTERP 装载、完成重定位与 libc 初始化，打印 `GLIBC-HELLO-42 len=.. pid=..` 与 `GLIBC-STRLEN 6`，退出码 0。P1 出口条件的前半（动态 glibc hello）达成；后半（coreutils）属第二步。

## 途中修掉的三个内核 bug

| bug | 症状与定案 |
|---|---|
| execve 继承父进程 brk 基线 | ghello 的 lx_brk_cur 比自身镜像末端高 0x50000（父 mksh 的 brk 末端经 fork 带入、装载只上抬不清零），ld.so 据此把 sbrk 堆建在未映射区 #PF。修复：load_elf_src 解析段前按镜像清零重推 lx_brk/lx_brk_cur/lx_brk_cap |
| fd 槽位复用不清零 | 第二次 opendir 继承上一个目录 fd 的枚举游标。修复：ep_alloc/ep_alloc_from 分配时整槽清零 |
| **每进程 syscall 栈 16KB 溢出（本步主案，即"ghello 退出后偶发 #GP"）** | 见下节 |

## 主案：16KB syscall 栈溢出（2026-10-27 关闭）

**症状**：ghello 打印 exit code=0 后不久，内核在一条 iretq（rip 0x197E6927 多构建恒定）上以错误码 0x200 #GP 硬停；另有 #PF 型变体。约半数轮次复现，纯时序相关。

**定案**：受害者是父进程 mksh——它在 rt_sigsuspend 里等 SIGCHLD，其 syscall 帧尾（rip/cs/rflags/rsp）在一次 thread_yield 切换内被覆写成一扇区磁盘数据（cs=0x200、rsp=0x1AE58000 为常值）。gdb 写监视点（盯 cs 槽）当场抓到肇事指令：NVMe 驱动 io_op 的逐字节拷贝循环，执行时 rsp 已越出本进程 kstack 下界 0x60 字节。栈高水位实测对上：execve 装载＋FAT32 目录遍历链在 16KB 栈上最深用 **16,600 字节（0x40D8）**，溢出约 200–800 字节（dentsprobe 链 0x3DB8≈15.8KB 也已贴边），正好踩进物理相邻（kmalloc 步长 0x4010）的父进程 kstack 顶部——父帧尾首当其冲。排除项均有仪器实证：帧拷贝/重放、lx_sp 污染、wait4 跨进程帧所有权、桩结构对称性、信号 stash——全清白；memory.c 的 [0,4MiB) 保留是顺带留下的正确硬化，与本案无关。

**修复（永久进主线）**：
- lx syscall 栈 16KB → **64KB**（LX_KSTACK_BYTES；spawn/fork/clone 三处统一；高水位下约 4 倍余量）。
- **栈底金丝雀**：sched_set_lx_sp 时在新栈底部植入魔数并以 0xA5 图案描满整栈，sched_common 每次切换校验金丝雀——再有路径吃满整栈会立刻响亮打印 [KCAN]，不再静默踩邻居。
- **高水位报告**：进程被 wait4 回收时打印 [HWM] 栈深峰值，栈尺寸从此有数据可依。

**验证**：带仪器构建 o71 连跑 3 轮 11/11（零故障零触发）→ 拆全部临时仪器（FCHK3/TAILCHK/SUSCHK/SDUMP）→ 干净构建 o71 再连跑 3 轮 11/11、回归 o64/o61/o68 全绿。附带修了 o71 验收自身的快照误报（GLIBC_STRLEN 改串行 wait_for 判定）。

## 下一步

P1 第二步：标准 glibc 根文件系统布局（/lib64/ld-linux-x86-64.so.2、/lib/x86_64-linux-gnu/ 标准路径）＋宿主真 coreutils（ls/cat/cp，glibc 动态）上机冒烟——达成即 P1 出口条件齐备。其后按 P1 清单逐项：select/pselect、memfd_create、renameat、fallocate、inotify/signalfd 基础、/proc/self/status 合成、低地址双 ET_EXEC 进程同存活互扰 bug。
