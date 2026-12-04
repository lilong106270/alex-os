# LongOS 4.19 — O2 硬件覆盖轮报告（SATA、多控制器、真关机）

日期：2026-10-21。承接 O1 安装器轮与差距分析（差距一：硬件覆盖）。
本轮交付三件：**AHCI/SATA 驱动、NVMe 多控制器、ACPI 关机/重启**。

## O2-1 ACPI 关机 + reboot

- `acpi.c` 在原 MADT 遍历中顺带捕获 FADT：PM1a_CNT 取传统字段或
  X_PM1a_CNT_BLK GAS（IO 空间才用）；DSDT 中扫描 `\_S5` 包（解析
  AML PkgLength 后取两个 SLP_TYP 值）。
- `poweroff` 命令：向 PM1a（及 PM1b）写 SLP_TYP|SLP_EN，机器真
  断电。**验收是硬的**：qemu_power_test.sh 不带 -no-shutdown 启
  动，敲 poweroff 后 QEMU 进程必须自己退出——PASS；reboot 后启
  动标记必须出现第二次——PASS。
- `reboot` 原本是打印一句话的假命令，本轮改真：内核 `power.c`
  三级瀑布——8042 键盘控制器 0xFE 复位脉冲 → 0xCF9 复位控制寄
  存器 → 空 IDT 三重故障兜底。
- 途中事故：初版 FADT 偏移写错（X_DSDT 误用偏移 76，真值 140；
  76 是 PM_TMR_BLK），把 0x62000000608 当 DSDT 指针读，启动期
  #PF。靠固件异常转储里的 RAX 值定位，一次修正；同时给所有
  FADT 指针加了 <4GB＋对齐的合理性闸门，野值不再能打穿启动。

## O2-2 NVMe 多控制器

- `nvme.c` 从单例整体重构为每控制器状态（池 4 个控制器、命名
  空间引用池 32），寄存器/队列/identify/轮询全部按控制器参数
  化；中断处理轮询全部已就绪控制器（共享向量 0x50）。
- **真 bug**：DMA 池按 `[4][小尺寸]` 声明时只有整数组 4096 对
  齐，第二控制器的 admin SQ/CQ 切片偏移 1024/256——队列基地址
  未按控制器页对齐，QEMU 在 enable 时置 CFS（第一个控制器用切
  片 0、正好在对齐基址上，所以一直没暴露）。修法：每片填充到
  整页 4096。AHCI 池经同类检查无此问题（步幅本身满足对齐）。
- 验收：qemu_o2_test.sh 双控制器拓扑，第二个控制器 namespace
  0xA0000 扇区（320 MiB）识别正常，且 `install 2` 跨控制器装机
  PASS。

## O2-3 AHCI/SATA 驱动

- 新驱动 `ahci.c`：ABAR 取 BAR5；GHC.AE 置位；按 PI 位图扫端
  口（上限 8 个注册盘）；端口初始化（停引擎→CLB/FB→FRE→必要
  时 COMRESET→ST）；IDENTIFY 取 LBA48/28 容量；READ/WRITE DMA
  EXT 单槽轮询、128 扇区一块过 128 KiB bounce；FLUSH CACHE EXT
  供 WAL 同步。签名非 ATA 盘（ATAPI）跳过。
- 空端口快速路径：SSTS.DET==0 只等一段短暂链路训练宽限，不再
  每口烧满 COMRESET 等待——此前双 HBA 共 10 个空口让启动慢到
  超出测试时间窗，看着像死机。
- 副作用（预期内）：q35 的 IDE 启动盘挂在内置 ICH9 上，本轮起
  它也以普通块设备出现（`install` 列表可见）；安装器仍硬拒绝
  当前挂载的系统卷，目标由操作者两段确认。

## 验收（全绿）

- 新增 qemu_o2_test.sh：SATA 盘作系统卷启动＋storagetest
  PASS；双 NVMe 控制器＋跨控制器 install PASS。
- qemu_power_test.sh PASS；官方两段式 PASS；qemu_install_test.sh
  PASS；宿主机 4/4；探针 23/23（false 计数全 0）。
- 两个测试脚本的 [BLOCK] 计数预期 2→3（AHCI 启动盘注册所致），
  o2 脚本默认日志目录改到 /tmp（原 artifacts 深路径使 QEMU 的
  unix socket 超过 108 字节上限、VM 起不来）。
- 安装介质已用新 EFI（290,816 字节）刷新：
  results/LongOS-4.19-install.img。

## 诚实的边界（更新）

- 仍然只在 QEMU/OVMF 验证，未上真硬件。
- AHCI：单命令槽轮询、无 NCQ、无热插拔、ATAPI 光驱不支持；
  端口上限 8 块盘。
- NVMe：控制器池上限 4；每控制器单 I/O 队列对（轮询）。
- ACPI：只做 S5 关机与复位；无 S3 睡眠、无 ACPI 事件（电源键）。
- USB 存储、分辨率自适应、多核仍是后续轮次（O3/O4）。
