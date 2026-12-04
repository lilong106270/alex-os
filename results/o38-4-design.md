# O38-4 设计：低地址 Linux 进程（经典 0x400000 二进制）（2026-10-24)

## 问题

经典 ET_EXEC 二进制（busybox-static、普通 gcc -static）链接在 0x400000，
绝对地址写死，装载器无法搬迁。而 Alex OS 内核用低地址恒等映射：每进程
页表是内核页表的全量拷贝，slot 0 是共享的监管恒等树，0x400000 正压在
内核地盘上（O38-1 实证：入口取指即 #PF）。

## 代码考古结论（2026-10-24 实测）

- 调度切换完全集中在 sched.c 的 sched_common()：帧拷贝进 saved[]、**CR3
  只在一处写入**（want = 线程 cr3 或 kernel_cr3)、switch_exit iretq 重放。
  线程自带 cr3 字段——低进程对调度器只是"又一种 cr3"。
- 内核恒等映射（paging.c）：2MB 大页叶子（PD 层 PG_PS)，覆盖 RAM＋
  36GB MMIO＋64 位 PCI 孔。CPU 要读的结构（IDT/GDT/TSS/RSP0 栈/中断桩/
  驱动全局）**全部位于内核镜像所在的低 4MB 内**。
- PMM（memory.c）是位图分配器，memory_init 从 EFI 内存图建池，先到先得
  从低地址向上分配。

## 方案：预留带＋私有镜像 slot 0（不动内核布局）

1. **预留带**：memory_init 里把物理 [4MiB, 20MiB) 整段标为已用。此后任何
   内核结构（页表、线程栈、DMA、堆）永远不会落在该带内，其恒等 VA 在
   内核 CR3 下无人触碰。代价：16MiB RAM（512MiB 中可忽略）。
2. **私有镜像**：低进程的 pml4 不再共享 slot 0，而是：PDPT[1..511] 共享
   内核指针（只读使用）；PDPT[0] 指向新建 PD——逐项拷贝内核 PD（2MB
   监管叶子照旧，含 IDT/GDT/栈/MMIO 所在区段），仅带内 8 个 2MB 块换成
   新建 PT，PT 内先填恒等监管 PTE。
3. **装载**：ELF 段经既有 map_user 写入带内 PT（只覆盖镜像实际页），
   其余带内页保持恒等监管映射——中断在低进程上下文落地时，处理路径
   触及的一切内核 VA 全部可达。
4. **栈/mmap**：低进程栈放在 slot 254（0x7F0000000000，内核树为空，
   map_user 新建用户树），mmap 区在栈下 128MiB 起 bump；brk 就在带内
   镜像之后，上限 BAND_HI。
5. **模式判定**：spawn 时预扫程序头：Linux 人格＋ET_EXEC＋全部 PT_LOAD
   落在 [0x10000, BAND_HI) → 低模式；ET_EXEC 落窗口 → 窗口模式；
   ET_DYN → bias 模式（O38-3)。三者共用 lx_dispatch。

## 为什么成立

- 中断/异常入口只依赖低 4MB 内的结构与镜像的 PD 拷贝——带外 VA 全部
  原样可达；带内除镜像页外的页保留恒等监管 PTE，所以"镜像带里恰好压
  着某个内核结构"的 O38-1 式冲突被预留带从物理层根除。
- 两个低进程各有私有 slot 0，互不干扰（O38-1 否决的共享树方案的问题
  不存在）；原生进程路径零改动。

## 分期

- **O38-4a**：预留带＋镜像构建＋低模式装载/栈/mmap/brk 上限；证明二进制
  = lxhello 恢复经典 0x400000 链接，经 lxhello 命令跑通（write/open/
  exit＋文件落盘），同 boot 内 lxmusl（窗口模式）回归。
- **O38-4b**：busybox-static（glibc）实挑战：apt 下载解包，lxrun 运行
  echo/ls 等 applet；按 "[LX] unimplemented syscall" 日志证据驱动补齐
  （预计 getdents64/clock_gettime/prlimit64/rseq 等）。
