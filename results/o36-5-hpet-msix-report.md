# O36-5 HPET 主时钟源 + MSI-X —— 已收官（2026-10-23，QEMU 11/11）

## HPET 主时钟（新文件 src/hpet.{c,h}）
- HPET Timer0 周期 10ms 驱动 sched_tick，替代 LAPIC 定时器成为主节拍源；LAPIC 保留校准与回退（hpet_clocksource_init 失败时 apic_timer_start 照旧）。
- 投递路径双轨：优先 FSB(MSI)——但 QEMU 的 HPET 能力寄存器 t0cfg=00FF010400000030 实测 FSB 能力位（bit15）为 0，未实现；遂走 IOAPIC 路由：从 route 能力掩码（高 32 位 0x00FF0104）选引脚 2，ioapic_route(2 → 向量 0x52)。注：GSI2 的 IOAPIC 条目原挂 IRQ0→0x20，本系统无任何设备驱动 PIT 通道 0 中断（节拍一直是 LAPIC 内部定时器），故改挂无冲突。
- period_fs=0x989680（10ns，100MHz），ticks_per_10ms=1,000,000。系统监视器 HPET 行同步标注 ", clocksource"。

## MSI-X（src/msi.c 真实现 pci_msix_enable，原为返回 -2 的空壳）
- 按 MSI-X 能力（0x11）定位表（BAR 从配置空间现读，兼容 bars[] 未填充的 pci_device_t），函数掩码下写条目 0（addr=0xFEE00000|dest<<12，data=向量，control=0），再使能并解掩码。
- NVMe：MSI-X 优先、MSI 兜底；Create IO CQ 的 IEN 位此前恒为 0（中断从未真开），现随 irq_on 置 1，IV=0。
- virtio-gpu：控制队列 queue_msix_vector=条目 0 → 向量 0x51，命令仍轮询 used 环，中断作完成信号计数。
- 内核 shell 新增 irqstat：打印时钟源、tick、hpet/nvme/gpu 三路中断计数。

## 中途真 bug（第一跑 6/11）
启用 IEN 后 storagetest FAIL：中断处理函数与提交线程同时 poll_io_cq，两个消费者推进 io_cq_head/相位导致完成丢失。修复为中断只计数、完成只由提交方单点消费（代码内已注记）。另第一跑 HPET_CLK 失败即 FSB 能力位缺失，回退路径当时已保住系统（clock=apic、tick 正常）。

## 验收（tools/qemu_o36e_test.py）PASS 11/11
HPET_CLK / MSIX_NVME / BOOT_READY / STORAGE_PASS / IRQSTAT×2（clock=hpet）/ TICK_ADVANCE / HPET_IRQ_LIVE（hpet_irq 与 ticks 增量 1:1，如 0x635→0x949 对 ticks 0x636→0x94A）/ NVME_IRQ_LIVE / GPU_IRQ_LIVE / POWEROFF。调试打印（t0cfg 转储）已清除，最终二进制复跑仍 11/11。

## 边界
- MSI-X 每设备只用条目 0（单向量）；NVMe 多队列多向量、legacy virtio 的 MSI-X 未接（仍轮询）。
- HPET 只用 Timer0；其余定时器未用。真机 HPET 若支持 FSB 会优先走 FSB 路径（代码就绪，未实测）。
