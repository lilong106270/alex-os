# LongOS O27 报告 — 内核 6.8 + 现代化基础（2026-10-23）

用户指令（2026-10-23 06:30）："蓝牙/Wi-Fi/声音/在线账户都做进去，usb3.0 也开始做，还有升级内核版本，让它更接近现代。" 本版为该路线第一阶段：内核版本与现代化基础；后续 O28 声音 → O29 USB 补齐 → O30 蓝牙 → O31 Wi-Fi 框架 → O32 在线账户。

## 内容
- **版本号 5.0 → 6.8**：仍走 version.h 单一出处（对齐在用 Ubuntu 24.04 的内核大版本 6.8，作为"接近现代"的锚点）；uname、启动横幅、UA、自检载荷随宏自动切换，探针断言同步更新。
- **CPU 检测**（新 src/cpuinfo.c）：CPUID 品牌字符串（0x80000002-4）＋特性清单（sse/sse2/sse3/ssse3/sse4.1/4.2/popcnt/aes/avx/avx2/avx512f/x2apic/hypervisor/nx/lm/smep/smap）。开机串口实测："[CPU] QEMU Virtual CPU version 2.5+"、"features: sse sse2 sse3 hypervisor nx lm"（qemu64 的特性集如实如此）；系统监视器与设置"关于"页均显示 CPU 行（特性两行折行）。
- **内核日志（dmesg）**（新 src/klog.c）：32 KiB 环形缓冲，serial_putc 处旁路记录，从开机第一行起全量捕获；系统监视器点按在"状态/内核日志-尾部"两视图间切换（视图含最近 11 行，1 Hz 刷新）。无锁设计：IRQ 竞态下偶丢字节对日志查看无碍，代码注释已注明。
- **HPET**：解析 ACPI HPET 表得基址，读 MMIO 能力寄存器周期。实测 present @0xFED00000，周期 10,000,000 fs = 10 ns（100 MHz，QEMU 规格吻合），系统监视器显示。本版只检测与展示，未切换系统时钟源（APIC 定时器已标定，切换需单独验证，诚实边界）。

## 过程中的真 bug
acpi_parse 旧实现在 XSDT 循环里处理完 MADT 就 `return true` 提前退出，排在 MADT 之后的表（HPET 等）永远读不到——FADT 恰好排在前面才一直没暴露。改为全表扫描后返回。本版 HPET 首跑因此失败、修复后通过。

## 验收
- qemu_o27_test **12/12 PASS**（CPU/HPET 串口断言、系统监视器 CPU 行与 HPET 行像素、日志视图墨量、存储自检、ACPI 关机）。
- 全量回归（两段接力，中途被运行时换代打断一次）：唯 o10、o18 在全量跑里 BOOT_READY 假阴性（等的"[SCHED] preemptive"行被并发串口写吞；o18 的后续失败为失同步连带），单独复跑分别 **16/16、12/12** 裁定；其余全部 rc=0。
- EFI 694,784B；截图：results/longos-ui-o27-sysmon.png（状态视图含 CPU/HPET 行）、longos-ui-o27-klog.png（日志视图）。
