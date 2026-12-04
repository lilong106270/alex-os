# LongOS 4.19 — O4 轮报告：GOP 分辨率自适应 + SMP 多核（启动 + 调度）

日期：2026-10-21。目标（O3 交付时定下的路线）：①显示不再写死 1280×800——启动时按固件提供的 GOP 模式自适应，桌面布局随分辨率参数化；②多核：AP 启动上线，并把单核调度器改成真正的 SMP 调度（线程/用户进程可在任意核上运行）。

## O4-1 分辨率自适应

- **efi_main.c**：GOP 模式选择。固件当前模式合格（BGR 像素格式、≥1024×600）则保留；否则枚举全部模式，选最大的合格 BGR 模式（上限 1920×1080）。启动打印 `[FB] GOP mode=<idx> <W>x<H>`。
- **desktop.c**：user tty 面板的几何（原点/宽高/边框/滚动按钮/点击与滚轮命中区）全部按 `scr_w()/scr_h()` 参数化，1280×800 下与原写死值逐像素一致。
- **process.c**：tty 文本原点与列数（clamp (宽度−96)/8，80..240，网格缓冲扩到 240 列）；`gui_open` 的窗口位置钳制改用实际分辨率（原写死 1280/770）。
- 验收（`tools/qemu_o4_test.sh` 的 R 阶段）：R1 用 MAXRES 测试变体（强制忽略固件当前模式）＋virtio-vga 切到 1920×1080，内核报告分辨率与 screendump 逐像素一致、storagetest 过；R2 用 2MB 显存的 std VGA 逼出 800×600（无合格模式时保留固件模式），同样全过。

## O4-2a AP 启动（新文件 smp.c）

- **acpi.c**：MADT 解析新增 type 0（Processor Local APIC）收集：使能位过滤、去重、上限 16 个 CPU。
- **Trampoline**：16/32/64 位三段启动桩复制到物理 0x8000；邮箱在 0x8F00（CR3、栈顶、入口函数、CPU 索引、started 标志）；桩自带临时 GDT（0x8F40）。
- **启动序列**：经 LAPIC ICR 发 INIT assert → deassert → SIPI（向量 0x08），无响应补发第二发 SIPI；每 AP 32KB 独立栈（PMM）。
- **ap_entry**：每 CPU 一份 GDT＋独立 TSS（16KB 栈，ltr 0x28）→ 重载共享 IDT（idt.c 新增 `idt_reload()`）→ LAPIC 初始化 → 置 online 标志。BSP 汇总打印 `[SMP] CPUs online=N of M`；内核 shell 新增 `smp` 命令（在线数＋每 CPU 心跳，串口与屏幕同步输出）。

## O4-2b 调度器 SMP 化（sched.c 重写、memory.c 加锁）

- **新文件 spinlock.h**：关中断保存式自旋锁；锁序固定 sched → heap → pmm。PMM 位图分配/释放与 kmalloc/kfree 全部加锁（heap_grow 改为锁外取页、锁内插入，永不嵌套同序反转）。
- **每 CPU 状态**：`cur`/`loaded_cr3` 改为每 CPU 数组；CPU 索引由 LAPIC ID 查 MADT 顺序表（与 smp.c 同一枚举源）。
- **挑选**：全局线程池槽位扫描（每 CPU 独立轮转游标），线程新增 `on_cpu` 防双核同选、`pinned_cpu` 标记每 CPU 的 idle 上下文（AP idle 在 th[] 池之外，MAXT 8 / MAXPROCS 8 上限不变）；只有 BSP 的 tick 推进全局时钟并唤醒睡眠者，AP 的本地 APIC 定时器只做抢占。
- **帧的家**：ring0 帧留在被中断线程自己的栈上原位重放（同级 iretq 不从帧恢复 RSP，位置是承重的）；ring3 陷阱帧从 per-CPU 的 RSP0 栈回迁到线程自己的栈槽（切到 ring3 时 RSP 由帧给出，安全）。这是本轮最关键的一处语义（见下"真 bug 2"）。
- **僵尸栈回收**：`reap_pending`＋集中扫描——栈只在所有者不在任何 CPU 上执行、且不是本次切换的被换出者时才释放（换出者的栈在下一次切换时回收）。
- **AP 接入**：`sched_ap_start()` 在 AP 上（关中断、trampoline 栈）构建该 CPU 的 idle 上下文、启动本地定时器、直接 switch_exit 进入 idle 线程，此后与 BSP 完全同权地被抢占调度。设备 IRQ 仍只路由到 BSP（IOAPIC 不变）。

## 本轮抓到的真 bug

1. **MS ABI 传参**（2a）：trampoline 最初按 SysV 约定把 CPU 索引放 %edi，但本树全树用 MS x64 ABI（参数在 RCX）——ap_entry 读到垃圾索引算出野指针，写穿后 #PF→双重故障→整机复位循环。QEMU `-d int` 日志实证后改为从邮箱直接 `movl 0x8F18,%ecx`。教训：本树所有汇编↔C 接口一律 MS ABI。
2. **帧回迁破坏 RSP**（2b 初版）：初版把所有被换出帧都搬到线程栈的固定槽位——ring0 线程恢复后 RSP 跑到栈顶，其调用链被抛弃，下一次 ret 跳进位图数据里执行（#PF 于 0x101827，cr2 为符号扩展野值）。改为按帧来源区分（见 O4-2b"帧的家"）后消失。
3. **验收侧三坑（均非内核问题，逐一实证）**：
   - QEMU monitor 的 sendkey 组合键语法是 `sendkey shift-a`（连字符）；写成 `shift+a` 被静默拒绝，大写字符全丢，一度误判为 PS/2 丢键/内核键盘 bug（埋点看到字节根本没到才转向）。
   - 组合键还需显式按住时长（`sendkey shift-a 500` 四字节全到；默认时长下组合键在 TCG 里会被压没）。
   - S 阶段漏了 `mkbin`（测试 ELF 由内核 shell 内嵌、靠该命令写入数据盘），`spawn /SPIN.ELF` 报 file not found；且 /tmp 是 512MB tmpfs，探针连跑会把镜像堆满（Errno 28），造成 12 个探针场景假失败——清理并逐个重跑后全绿。

## 验收结果

- `tools/qemu_o4_test.sh` **PASS**：R1 1920×1080、R2 800×600（内核报告与 screendump 一致＋storagetest）；S 阶段 -smp 4：`[SMP] CPUs online=4 of 4`、storagetest PASS、两个 SPIN 用户进程并发跑完（spin completions=2）、四个 CPU 的 idle 心跳均已起跳。
- 全量回归全绿：官方两段式持久化、install、power（ACPI S5 真关机/重启）、O2（AHCI＋双 NVMe 控制器装机）、O3（USB U 盘系统卷/装机/USB 键盘）五脚本；宿主机存储测试 4/4；探针 23/23 场景全量捕获零 False。
- 构建产物 BOOTX64.EFI 309,248 字节（O3 时 300,032）；安装镜像 `results/LongOS-4.19-install.img` 已按新 EFI 刷新（136,314,880 字节）；全量 diff 98 文件 8688 行。

## 诚实的边界

- 仍仅 QEMU/TCG 验证；未在真机上跑过多核（AP 启动时序、LAPIC 定时器校准都是 QEMU 数值）。
- 调度是"大内核锁"路线：单一全局调度锁＋分配器锁，文件系统/驱动内部没有细粒度加锁——靠当前验收与探针暴露可见竞态，未做压力级并发测试（多进程同时高频写同一文件等场景未验）。
- 线程挑选是全池轮转扫描，无负载均衡/亲和性：线程少的时段会出现一个 CPU 抓着两个线程乒乓、其他核空转的现象（功能正确，分布不均）。`smp` 命令的心跳统计的是 idle 循环次数，忙的核数值低，属预期。
- 被 kill 的线程若正在另一核上执行，要到它下一次调度点才真正停下（与单核时"杀不掉正在跑的自己"语义一致地推广）。
- MAXCPU 8（MADT 收集上限 16）；CPU 热插拔、IPI 抢占（跨核踢人）未做——唤醒靠各核自己的定时器 tick，最坏多等 10ms。
- 分辨率上限 1920×1080、下限 1024×600 是策略选择；无合格模式时保留固件模式（800×600 实测可桌面可用，但布局按比例压缩）。

## 路线图下一步（O5 候选）

用户空间加厚：更多 syscall、ush 引号/变量展开、文件权限位；或调度器负载均衡与 IPI 唤醒。等用户点单。
