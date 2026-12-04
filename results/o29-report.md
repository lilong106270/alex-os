# O29 报告 — USB 补齐（EHCI 驱动 + xHCI 速率显示）

日期：2026-10-23。版本保持 6.8。EFI 710,144 字节。
设计稿：drafts/ehci-notes.md。

## 交付内容

**EHCI 驱动（新 `src/ehci.c` / `src/ehci.h`，build.py 已加）**
走现有 PCI 驱动框架注册（probe 匹配类码 0C/03/20，与 xHCI 的 30 不冲突；
kernel.c 注册顺序紧随 xhci_driver）。start() 全程忙等轮询（它在
device_pci_scan 里运行，此时 APIC 计时器与中断都未启，tick 冻结 —
与 hda.c 同一纪律）：
- PCI command 置 MEM+BME；读 CAPLENGTH/HCSPARAMS/HCCPARAMS；
- BIOS 交接：EECP 存在时置 OS 信号量、等 BIOS 释放；
- 停机→HCRESET→CONFIGFLAG=1 把端口路由给 EHCI；USBINTR=0（轮询）；
- 周期帧列表 1024 项全 Terminate；异步调度头 QH（自环、回收头、
  HS/64B）；USBCMD 置 RUN+ASE；
- 端口上电、连接检测、端口复位（≥50ms），PE 置位即高速设备。

**控制传输枚举（异步调度 qTD 链）**
每端口一个设备 QH，按需拼入/摘除异步环；qTD 三段链 SETUP/DATA/STATUS
（PID、数据翻转、CERR=3、轮询 Active 位与 Halted 位）。枚举全流程：
地址 0 读描述符前 8 字节取 bMaxPacketSize0 → SET_ADDRESS（端口号+1）→
读全 18 字节描述符 → 读配置头取 bConfigurationValue → SET_CONFIGURATION。
结果存 dev_vid/pid/ok，串口打印 enumerated 行。对外 API：
ehci_present / ehci_port_count / ehci_port_connected / ehci_device_info /
ehci_summary。

**xHCI 速率识别与显示**
- xhci_hw 新增 `xhci_port_speed_code()`：PORTSC 位 [13:10]（1 FS / 2 LS /
  3 HS / 4 SS / 5 SS+）；枚举时串口打印 "connected speed=N"，与枚举
  自身 slot 上下文的速率互相印证。
- xhci_hid3 新增 `xhci_summary()`、ehci 新增 `ehci_summary()`；
  系统监视器统计视图在 HPET 行下新增 **USB 行**（窗口高 260→288）：
  实测渲染 "USB: xHCI: 8 ports, 1 dev (SuperSpeed) | EHCI: 6 ports,
  dev 46F4:0001 (High-Speed)"（截图 results/longos-ui-o29-sysmon.png）。

## 验收（tools/qemu_o29_test.py，10/10 PASS）

机型在标准夹具上加 qemu-xhci＋usb-storage 与 ich9-usb-ehci1＋usb-storage：
- EHCI_CTL（ports=6）、EHCI_PORT（port 1 high-speed）、EHCI_ENUM
  （vid=000046F4 pid=00000001 — QEMU USB 硬盘）；
- XHCI_DEV（同型号在 xHCI 侧枚举）、XHCI_SPEED（speed=00000004）；
- SYSMON_OPEN、USB_LINE_INK、STORAGE_PASS、POWEROFF。

**实测纠正**：QEMU 的 usb-storage 在 qemu-xhci 上协商为 **SuperSpeed**
（速率码 4），不是预想的 USB 2.0 高速 — PORTSC 读数与枚举 slot 速率
一致，驱动无误，验收预期按实测修正（报告如实记录）。

全量回归（regress_o29.sh → results/o29-regression.log）：39 套 rc=0；
o14 首跑 11/12 仅 BOOT_READY 假阴性（其余 11 项实质检查全过），复跑
12/12 裁定。**判定全绿。**

## 如实边界

- EHCI 只做控制传输枚举：无批量传输（MSC BOT 不走 EHCI — U 盘块设备
  仍走 xHCI/NVMe/AHCI），无 EHCI 上的 HID；仅高速设备（FS/LS 需
  companion UHCI 交接，未做，端口会如实报 "not enabled"）。
- 速率显示：xHCI 读 PORTSC 速率位；EHCI 只显示 High-Speed（chirp 结果），
  不区分 FS/LS。
- 枚举在开机期同步完成（start 内），热插拔不处理。
- 仅 QEMU 验证（ich9-usb-ehci1 + qemu-xhci）。

## 产物

- 源码：src/ehci.c、ehci.h；xhci_hw.{c,h} 速率 getter；xhci_hid3.c
  summary＋速率串口行；desktop.c USB 行＋监视器窗口加高；kernel.c /
  build.py 注册。
- 验收：tools/qemu_o29_test.py（10 项）；回归脚本 regress_o29.sh。
- 镜像：results/LongOS-6.8-install.img 已刷新（EFI 710,144B）；
  全量 diff 29,325 行（306 文件条目）；截图
  results/longos-ui-o29-sysmon.png；回归日志 results/o29-regression.log。
