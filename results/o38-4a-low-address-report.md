# O38-4a Linux 低地址进程：经典 0x400000 二进制已可运行（2026-10-24）

## 结论

**经典链接（0x400000）的 ET_EXEC 二进制在 Alex OS 上跑通：QEMU 验收
o38d 8/8**——低进程 lxhello（恢复经典链接）打印、写文件落盘、exit 0；
同一 boot 内紧接着窗口模式 musl 程序连跑成功；回归 o38c 11/11、
o36f 6/6 无回退。设计见 o38-4-design.md。

## 实现（不动内核布局）

- **PMM 预留带**:memory_init 将物理 [4MiB, 20MiB) 标为已用——任何内核
  结构永不落在经典装载区，其恒等 VA 在内核 CR3 下无人触碰。
- **私有镜像 slot 0**(lx_build_low_pml4)：低进程 PDPT[1..] 共享内核
  指针；PDPT[0] 为新建 PD（拷贝内核 2MiB 监管叶子），带内 8 块换成
  新建 PT（预填恒等监管 PTE)，装载器只覆盖镜像实际页。中断/异常
  路径依赖的结构（IDT/GDT/TSS/栈，均在低 4MiB）在此 CR3 下全可达。
- **模式判定**：spawn 预扫 PT_LOAD——全落带内 → 低模式（栈/mmap 移至
  slot 254 的 0x7F0000000000 下方，brk 上限 BAND_HI)；落窗口 → 窗口
  模式；ET_DYN → bias 模式。三者共用 lx_dispatch 与范围检查
  （lx_range_ok 按模式判定）。

## 本轮挖出的两个真 bug（均已修）

1. **镜像中间级缺 PG_U**：页表走查中用户可达性是各级 U 位的 AND；
   镜像的 pml4/pdpt/带内 PD 项最初只带 P|RW，叶子 U 位被 AND 掉，
   入口取指即 #PF（o38d 首跑 5/8)。修：三处中间项加 PG_U（恒等叶子
   保持 U=0，仍为监管专属）。
2. **lx 退出路径 swapgs 不平衡（O38-1 潜伏）**：exit/exit_group 在
   lx_dispatch 内直接 sched_exit_frame、永不返回入口，入口的 swapgs
   没有配对回滚——CPU 的 GS 状态被留在交换态，**同一 boot 内第二个
   Linux 进程的首次 syscall 必在入口处踩空 GS**（旧测试每 boot 只跑
   一个 Linux 进程，从未暴露；o38d 是首个双进程 boot)。修：
   lx_gs_restore() 在退出前回滚 swapgs，o38d 8/8 证实。

## 诚实边界

- 低模式镜像上限 16MiB（带大小）；栈/mmap 在 slot 254 私有树；
  两个低进程各有私有 slot 0 可并存（本轮验的是与窗口进程连跑，
  双低进程并存未单独验）。
- 下一步 O38-4b:busybox-static(glibc）真二进制挑战——预计补
  getdents64/clock_gettime/prlimit64/rseq 等调用，按未实现日志驱动。
