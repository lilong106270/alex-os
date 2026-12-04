# LongOS 4.19 输入层修复报告（2026-10-20 晚）

## 结论

官方两段式验收 **全 PASS（无人干预完整跑，退出码 0，耗时约 19 秒）**：

```
NVMe test disk verification: PASS (GPT CRC, FAT32 BPB, reserved WAL, FAT mirrors)
[NVMe STORAGE TEST] PASS create/write/readback
[NVMe DIRECTORY TEST] PASS mkdir/create/unlink/rmdir
[NVMe PERSISTENCE] PASS reboot readback
QEMU NVMe PERSISTENCE TEST: PASS (two boots, WAL-backed file survives restart, mkdir/create/unlink/rmdir)
```

日志：`results/acceptance-final.log`（运行目录 /tmp/lq15）。宿主机测试 `tools/test_storage_host.sh` 4 项 PASS，无回归。完整改动：`results/longos-419-fix.diff`（12 个文件）。

## 为什么验收机的键盘从来没通过电

初始故障是 storagetest 经 sendkey 注入无反应。逐层排查后发现这不是一个 bug，而是一串互相掩盖的缺陷——每一层修好才暴露下一层：

1. **PS/2 键盘驱动是空桩**（keyboard.c）：`keyboard_irq()` 读完 0x60 直接丢弃；shell 输入只认 USB HID 队列，而验收机（q35）根本没有 USB 键盘。→ 重写驱动：set-1 扫描码翻译表、Shift 跟踪、E0 前缀处理，喂入与 USB 共用的 input_dev 队列；补全 i8042 初始化时序（禁端口→冲刷→配置 0x65→自检→设备复位→开扫描）；ki 处理函数内直接消费队列，不再依赖定时器轮询。
2. **IDT 门选择子与实际 CS 不符**（kernel.c）：IDT 门写选择子 8，但内核跑在 OVMF GDT 的 CS=0x38 上，中断一交付即故障。→ 新增自有 GDT（`gdt_install()`，code@0x08/data@0x10），lgdt＋远返回重载 CS 后再建 IDT。
3. **IOAPIC 发现函数从未被调用**（acpi.c）：`parse_madt_extra()` 无调用者，ioapic_init 以为系统有 0 个 IOAPIC，路由/解掩全是空操作。→ 在 acpi_parse 的 APIC 分支补调用（实测 ioapic_count=1、phys=0xFEC00000）。
4. **apic_init 从未被调用**（kernel.c）：`apic_eoi()` 与 LAPIC 定时器全是空操作。→ 引导序列补 `apic_init(0xFEE00000)`；LVT 定时器改到已注册的向量 0x20 周期模式（原指向未注册的 0x40）。
5. **中断存根 ABI 错位**（isr.S）：构建目标是 Win64 COFF（第一参数在 RCX），存根却按 SysV 把帧指针放 RDI，`interrupt_dispatch` 读到的全是残值。→ `movq %rsp,%rcx`（原有 subq $32 正好是 Win64 影子空间）。
6. **IOAPIC 掩码位用错**（ioapic.c）：mask/unmask 误用 bit 0（应为 bit 16），一解掩就把向量号改掉。→ 改为 `(1u<<16)`。
7. **★最终根因：apic_init 的 CPUID 检查读错寄存器**（apic.c）：代码查 ECX bit 9（那是 SSSE3），真正的 APIC 存在位是 **EDX bit 9**。qemu64 型号没有 SSSE3 → apic_init 直接返回 false、LAPIC 指针 L 保持 NULL → apic_eoi 永远空转。后果：第一个键盘中断的 ISR 位永不清除，同优先级段（0x20-0x2F）整体堵死——投递链其实全通（IRR 里请求都在排队），只是再也进不来。串口 TRACE 实证：isr1 恒为 0x2、irr1 积压 0x3；手动直写 EOI 后中断立即恢复流动。→ 检查改 EDX bit 9。

## 输入修通后暴露的两个既存矛盾（与输入无关，原代码自带）

8. **FAT32 簇数上限与自带测试盘不兼容**（fat32.c）：内核所有事务路径把卷簇数上限硬编码为 100000（静态链数组同尺寸），而 `make_nvme_test_disk.py` 生成的测试盘有 **128,994 个簇**（131072 扇区、spc=1），于是任何建文件都返回 -ENOSPC——这个验收用它自带的盘永远过不了。→ 全部 100000 上限统一提到 262144（链遍历保护、cap/need 检查、6 个静态数组一致放大，.bss 约 +4MB）。
9. **验收脚本 quit 送达竞态**（tools/qemu_nvme_persistence_test.sh）：monitor_cmd 发完 `quit` 立即关 socket，QEMU 在执行前会话已断开，脚本在 `wait` 上无限挂起（失败路径走 trap 的 SIGTERM 所以以前没暴露）。→ quit 后加 `time.sleep(.5)` 再关闭。

## 备注

- 本轮所有串口调试打点（[DISP]/[KI]/[TRACE]/[ST]/[CF]/[WC] 等）已全部剥除，交付的是干净树。
- 修复前基线（原版 4 处根因：efi_main 偏移、nvme.c 打包、CID 掩码、MSI→轮询）保持不变，本报告只覆盖接手后的输入层与上述两项。
- 下一步候选（待用户拍板）：无。输入层工单关闭。
