# LongOS O25 报告 — 系统必备驱动补全（2026-10-22/23）

用户指令"把所有系统必备的驱动装进去"。审计后已有：PS/2 键鼠（带滚轮）、NVMe、AHCI SATA、USB xHCI+HID+U 盘、RTL8139 网卡、RTC/APIC/ACPI/串口。真正的缺口是另外两代主流硬件：Intel e1000 网卡、PATA IDE 磁盘、virtio 磁盘/网卡。本轮四个新驱动全部落地，网络栈与块层各抽象出一层后端接口，新硬件即插即用。

## 新增驱动
- **e1000 网卡（net.c 后端）**：先把协议栈与硬件解耦——栈只认 `nic_tx`/`nic_rx_poll` 两个后端指针，RTL8139 原实现平移为后端之一（行为与日志逐字不变）。e1000 后端覆盖 8254x 系列（8086:100E 等 7 个 ID）：MMIO、RAL/RAH 读 MAC（EEPROM 兜底）、256 项收发描述符环、RCTL SECRC 剥校验。QEMU 默认网卡即此型号，真机 Intel 网卡同族。
- **PATA IDE 磁盘（ide.c）**：按 AHCI 的 driver_t 形态接入设备管理器（类码 01/01），PIO 轮询、LBA28、双通道×主从、ATAPI 跳过、浮空总线快速判无盘。q35 的 if=ide 实际挂在 ICH9 AHCI 上（验收中实证），故用真 PATA 控制器 piix3-ide（8086:7010）验证——VirtualBox/VMware 默认正是这类控制器。
- **virtio 传输层（virtio.c）+ virtio-blk（virtio_blk.c）**：legacy(0.9) 传输：状态机握手、vring 队列分配/提交/等待、设备配置读取。与 blk 共用；FLUSH 特性位协商后走真刷盘，未提供则按无易失缓存语义直通。
- **virtio-net（net.c 后端）**：RX 队列预投 hdr+数据描述符对、TX 单飞链提交，MAC 读自设备配置（仅协商 F_MAC，帧头保持 10 字节）。

## 验收与回归
- **qemu_o25_test 18/18 PASS**（四机位：e1000+NVMe / PATA 数据盘 / virtio-blk 数据盘 / virtio-net+NVMe），网络机位都跑完整的商店目录+TCP/HTTP 安装，存储机位都跑 storagetest 可写验证。
- 过程中修掉的真问题：① virtio 设备配置区偏移误判（按"有 MSI-X 能力"选了 0x18，实际偏移取决于 MSI-X 是否**启用**——我们从不启用，恒为 0x14；串口实证后改正）；② virtio-net RX 缓冲数算错：每缓冲占 2 个描述符却按队列深度投了双倍，把描述符表写溢出进环区（表现为 HTTP 头能到、正文段丢失），改投 qsize/2 后全通。
- 全量回归（regress_o25.sh，29 套件 + 宿主机 + 探针 6）：唯 o15 在全量跑里 PAYLOAD_SUM 一项假阴性（满载采样抖动的已知模式，COPY_SUM 等其余 9 项全过），单独复跑 **10/10 PASS** 裁定，其余全部 rc=0。
- EFI 678,400B；diff 26,830 行；安装镜像已刷新。

## 边界（如实）
- virtio 只做 legacy(0.9) 传输：纯 modern-only 设备（1AF4:104x，无 I/O BAR）不识别；QEMU/真机主流的 transitional 设备（1AF4:100x）不受影响。
- e1000 只覆盖 8254x 家族：e1000e（82574）与 igb/igc 的描述符模型不同，未做。
- IDE 为 PIO 模式（无 UDMA）：老盘/虚拟机够用，大文件吞吐低于 AHCI DMA。
- EHCI/UHCI（USB 2.0/1.1 主机控制器）未做：现有 USB 栈是 xHCI 专用形态，再写一套 EHCI 枚举+HID 是独立工程；只有 EHCI 的老机器上 USB 键鼠/U 盘仍不可用——这是"必备驱动"清单里唯一剩下的缺口。
- Wi-Fi/蓝牙/声卡无子系统，未在本轮范围（用户已定口径：不做假面板，真需要时立驱动项）。
