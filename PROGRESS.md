# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-25）

**顺序**：宿主单测→驱动落地→构建 s149prod→KVM rig→门禁→演示 demo-s149.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s149/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 不可用时 18822 直连主连接、ts 代理兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §178.1 裁决（2026-12-24 收官）
**达成**：宿主单测 9/9；KVM rig 12/12（boot1 三 PASS+DHCP ip=10.0.2.15+chardev 文件含 ALEXS149+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默；过程 7/12→12/12，失败串口 rig-diag1/2/3/4/6 存档）；s149prod EFI 0cbe679f22232d70（7,886,848B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s149/。
- ne2k_isa：预登记假设①（iobase 0x300 DHCP 通）被证伪——0x300 时 PROM/TX 正常（filter-dump 抓到合法 DHCP Discover、TX 帧回读逐字一致、ISR PTX）但 RX 环恒空、slirp 无回复（rig-diag1-4/6 定罪）；改 iobase=0x320 后 DHCP 即通（diag 抓包 offer/ack 齐）。机制修正：探针序 0x320 优先（0x300 为本客机 SMC/SB16 探针区，根因未在客机探针与芯片组译码间隔离，如实记），ISA 8 位 byte DMA（DCR 0x48）、PROM 字节双写取 prom[2k]、RCR 混杂 0x1C，注册 netdev "NE2000-ISA"（rig boot1+demo boot DHCP 均通）。
- ioh3420（8086:3420 class 06/04）：PCIe cap 0x10、secbus=1、link 1x2.5GT/s PASS（rig boot1+demo boot；仅认领未做热插拔/电源管理）。
- isa-debugcon（0xE9）：readback=0xA5 在位门、写 ALEXS149 至 chardev 文件逐字一致 PASS（rig boot1+demo boot）。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 58/60；o177 首跑 P0 install 失败超时（o177-first 存档）、复跑1 media disk 未找到 harness 崩、复跑2 17/17；多结果均记。①未现身，确认实捕累计仍 18 例，挂账不变。判据未改。
**演示**：demo-s149.mp4 262246B 真屏实录，三 PASS 均在 demo boot 串口实证（demo PCI 槽满省 vmcoreinfo、ne2k_pci 与 ne2k_isa duplicate SaveStateEntry 省 ne2k_pci，均以 rig 证据为准如实记），同步 GitHub demos/。下一步选项：P7 第四十五步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §179 阶段一百五十：P7 第四十五步 tpci200、pci-testdev、isa-debug-exit（督查发令自动衔接）
### §179.0 预登记（落盘后不事后改）
**背景**：s149prod 基线（EFI 0cbe679f22232d70），fix29 定版，①确认实捕累计 18 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 -device help 全量实查＋试启 info pci）：tpci200（1498:30c8，subsys 1498:300a，IndustryPack 载板，BAR0 mem128/BAR1 IO128/BAR2 mem256/BAR3 mem1K/BAR4 mem32M/BAR5 mem16M，ipoctal232 须挂其 IndustryPack 总线 bus=tp0.0 可启）/pci-testdev（1b36:0005 class 02/55，BAR0 mem4K/BAR1 IO256）/isa-debug-exit（iobase 默认 1281=0x501、iosize 2）模型均在且可启动；xen-platform 需 Xen guest 本批不选（如实记），tpm 需 swtpm 宿主无。本批选 tpci200（TEWS IndustryPack 载板，rig 插 ipoctal232 八口串口卡验 ID PROM）+pci-testdev（QEMU PCI 测试设备寄存器面）+isa-debug-exit（Bochs/QEMU 调试退出口，fw_cfg 门控同 s147 ib700 口径）。
**假设（待证伪）**：①tpci200：BAR0/BAR2 为 IP 槽 ID 空间，ipoctal232 在槽时 ID PROM 魔数 "IPAC" 可读（字节步距 1 或 2 待 diag 转储定罪），manuf/model/rev 照打印，[TPCI200] PASS；无 1498:30c8 静默。仅认领+ID 读，不驱动 IP 卡功能。②pci-testdev：BAR0+0x00 test 寄存器写图案读回一致，+0x04 irq-type 读值照打印，[PCI-TESTDEV] PASS；无 1b36:0005 静默。③isa-debug-exit：无读回在位门，fw_cfg 门控 opt/alex.s150exit 缺席时静默永不写；门控在场时写 0x33 至 0x501，QEMU 以退出码 (0x33<<1)|1=103 退出（rig boot3 实证），串口先打 [DEBUG-EXIT] 行。
**选单**：①tpci200.h/c（纯函数：id 匹配/ID PROM 魔数判定）②pci_testdev.h/c（纯函数：id 匹配/图案判定）③debug_exit.h/c（纯函数：端口/退出码映射）④patch_s150_kernel 接线+build.py files ⑤宿主单测 test_s150_host。
**判据**：宿主单测全过；KVM rig qemu_s150_test（boot1: tpci200+ipoctal232+pci-testdev+isa-debug-exit 未门控，TPCI200 PASS+PCI-TESTDEV PASS+DEBUG-EXIT 静默+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默；boot3: isa-debug-exit+fw_cfg 门控，QEMU 退出码 103+[DEBUG-EXIT] 串口行）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s150prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 TEWS 载板/真 IP 卡/真机 debug-exit 未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s150prod→KVM rig→门禁→演示 demo-s150.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s150/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 不可用时 ts 代理直连、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §179.1 裁决（2026-12-24 收官）
**达成**：宿主单测 8/8；KVM rig 13/13（boot1 三驱动 PASS+SPLASH+debug-exit 未门控静默，boot2 pcnet DHCP+SPLASH+三新驱动静默，boot3 fw_cfg 门控 debug-exit QEMU 退出码 103+[DEBUG-EXIT] 行；过程 11/13→13/13，失败串口 rig-diag1 存档）；s150prod EFI e25639ca00bd623d（7,890,432B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s150/。
- tpci200（1498:30c8）：预登记假设①（BAR0/BAR2 为 ID 空间）被证伪——BAR0 是本地配置寄存器文件（rev +0x00、status +0x0C，rig-diag1 转储与文档 local-config 图案逐字一致）；机制修正后扫描 BAR2..BAR5 LAS 窗，ID PROM 魔数在 BAR3 off=0x80 stride=2，manuf=0xF0 model=0x22 rev=0xA1 PASS（rig boot1+demo boot）。仅认领+ID 读，未驱动 IP 卡功能。
- pci-testdev（1b36:0005）：预登记 test 寄存器往返假设被证伪（rig-diag1 back=0）；改 test 编号协议（写 test=0、读 width=1/off=0x800/data、写回、count=1、mark=0xFA、name=mmio-no-eventfd）PASS（rig boot1+demo boot）。
- isa-debug-exit（0x501）：fw_cfg 门控 opt/alex.s150exit 缺席静默永不写（rig boot1/boot2/demo boot）；门控在场写 0x33、QEMU 退出码 103 实证（rig boot3）。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 56/60；o177 17/17。①未现身，确认实捕累计仍 18 例，挂账不变。判据未改。
**演示**：demo-s150.mp4 230371B 真屏实录（90.5 秒，帧核验桌面），TPCI200/PCI-TESTDEV 两 PASS 在 demo boot 串口实证（demo PCI 槽满省 ioh3420/lsi53c895a，debug-exit 未门控静默以 rig boot3 退出码证据为准如实记），同步 GitHub demos/。下一步选项：P7 第四十六步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §180 阶段一百五十一：P7 第四十六步 pxb-pcie、x3130 PCIe switch、pc-testdev（督查发令自动衔接）
### §180.0 预登记（落盘后不事后改）
**背景**：s150prod 基线（EFI e25639ca00bd623d），fix29 定版，①确认实捕累计 18 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 -device help 全量 426 项实查＋试启 info pci）：pxb-pcie 呈现 1b36:000b Host bridge（bus_nr=16）、x3130-upstream 呈现 104c:8232 PCI bridge、pc-testdev/hyperv-testdev 为 ISA 设备（不在 PCI 面）；xen-platform 需 Xen guest 本批不选（如实记），tpm 需 swtpm 宿主无，virtio-keyboard/mouse/tablet 与既有 virtio_input 同 ID 不重复选。本批选 pxb-pcie（PCIe expander host bridge 认领，补桥类）+x3130（TI PCIe switch upstream/downstream 认领）+pc-testdev（ISA 测试设备寄存器面，补 s150 PCI 版）。
**假设（待证伪）**：①pxb-pcie：PCI 1b36:000b、class 06/00 host bridge、header type 0，id/class/bus 照打印，[PXB-PCIE] PASS；无 1b36:000b 静默。仅认领不做 NUMA/热插拔。②x3130：upstream 104c:8232、downstream 104c:8233（假设），class 06/04，secondary bus 照打印，两者齐见 [X3130] PASS；无 104c:8232 静默。仅认领不做热插拔/电源管理。③pc-testdev：ISA IO 0x200 起 test 头协议同 s150 PCI 版（+0 写 test 号、+1 width、+4 offset、+8 data、+0xC count），写 test=0 后 width∈{1,2,4}、按 offset 写 data 后 data=0xFA 且 count>=1，[PC-TESTDEV] PASS；0x200 区读全 FF（无设备）静默。协议不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①pxb_pcie.h/c（纯函数：id/class 判定）②x3130.h/c（纯函数：up/down id 判定）③pc_testdev.h/c（纯函数：端口/width/mark 判定）④patch_s151_kernel 接线+build.py files ⑤宿主单测 test_s151_host。
**判据**：宿主单测全过；KVM rig qemu_s151_test（boot1: pxb-pcie bus_nr=16+x3130-upstream+xio3130-downstream+pc-testdev，PXB-PCIE PASS+X3130 PASS+PC-TESTDEV PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s151prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 pxb 拓扑/真 TI switch/真机 pc-testdev 未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s151prod→KVM rig→门禁→演示 demo-s151.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s151/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 不可用时 ts 代理直连、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。

### §180.1 阶段一百五十一裁决（2026-12-24 21:35）

- 达成 3/3：pxb-pcie（1b36:000b host bridge，rig bus0 dev5 class0600 hdr0）、x3130（upstream 104c:8232 secbus=1、downstream 104c:8233 预登记假设证实 bus1 secbus=2）、pc-testdev（ISA）。均未实机验标注。
- pc-testdev 预登记 0x200 test 头假设证伪：rig diag1-5（q35/i440fx IO 扫描 0x100-0xFFF 无 0x200 窗口，存档 rig-diag1-5.log）；QEMU 模型寄存器图为 0xE0 数据锁存/0xE4 flush/0xE8 字节锁存/0x2000 IRQ 线。机制修正后 latch=A151C0DE byte=5A irq=0 PASS。字节锁存初版用 +1（0xE9）与 isa-debugcon 惯例地址重叠、演示 byte=A5 FAIL，改 +0 后重建重跑 rig/门禁/演示全过。
- 宿主单测 8/8；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+三新驱动静默）；s151prod EFI 3991cadb27498892（7,891,968B）。
- 门禁（最终产品）：o153 run1 1/3（①命中，h3 冻结）run2/run3 3/3、复跑 3/3；o215 58/60；o177 17/17。双结果均记：此前一版 EFI（7d4fe12d）门禁 o153 3/3x3、o215 首跑 54/60 未达判据（①命中 boot3 h1/h2 冻结）复跑 59/60、o177 17/17。gate2 o215 B5B6 halt signatures=4（h1 冻结）亦为①。
- ①确认实捕本阶段 +3，累计 21 例（s148 时 18；本阶段 gate1 o215 boot3、gate2 o153 run1、gate2 o215 boot4），挂账监测不阻塞。
- 演示 demo-s151.mp4 264,414B 93.5s 真屏实录，帧核验桌面（1663 色），串口三驱动 PASS；演示 PCI 槽满省略 tpci200/pci-testdev（rig 证据 s150），pxb-pcie 演示用 bus_nr=32（与 pxb-cxl 16 避让）。同步 GitHub demos/。
- xen-platform 需 Xen guest 本批未选如实记。未封版，fix29 仍定版；build EFI 已还原 fix27（07f59b6d）；无 QEMU 残留，geph5 active；证据备用机 results/o152-fix29s151/（33 文件）。

## §181 阶段一百五十二：P7 第四十七步 cxl-rp、cxl-upstream、cxl-downstream（督查发令自动衔接）
### §181.0 预登记（落盘后不事后改）
**背景**：s151prod 基线（EFI 3991cadb27498892），fix29 定版，①确认实捕累计 21 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 -device help 全量 426 项实查＋试启 info pci）：cxl-rp 呈现 8086:7075 PCI bridge（bus16 dev0，BAR0 64bit 64K）、cxl-upstream 呈现 19e5:a128（bus17，BAR0 64K）、cxl-downstream 呈现 19e5:a129（bus18，BAR0 64K）；须 machine cxl=on（cxl=off 时 QEMU 拒启 "CXL host bridges present, but cxl=off" 定罪）；pxb 不能挂 PCIe 总线（拒启定罪）本批不选；xen-platform 需 Xen guest 本批不选（如实记），tpm 需 swtpm 宿主无。本批选 cxl-rp（CXL root port 认领，补 s148 cxl-type3 拓扑面）+cxl-upstream（CXL switch upstream port）+cxl-downstream（CXL switch downstream port）。
**假设（待证伪）**：①cxl-rp：PCI 8086:7075、class 06/04、header type 1，secondary bus 非零、BAR0 非零，[CXL-RP] PASS；无 8086:7075 静默。仅认领不做 HDM/热插拔。②cxl-upstream：PCI 19e5:a128、class 06/04、header type 1，secondary bus 非零、BAR0 非零，[CXL-UP] PASS；无 19e5:a128 静默。③cxl-downstream：PCI 19e5:a129、class 06/04、header type 1，secondary bus 非零、BAR0 非零，[CXL-DN] PASS；无 19e5:a129 静默。class/secbus/BAR 假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①cxl_rp.h/c（纯函数：id/class/secbus 判定）②cxl_up.h/c（纯函数：id/class 判定）③cxl_dn.h/c（纯函数：id/class 判定）④patch_s152_kernel 接线+build.py files ⑤宿主单测 test_s152_host。
**判据**：宿主单测全过；KVM rig qemu_s152_test（boot1: pxb-cxl bus_nr=16+cxl-rp+cxl-upstream+cxl-downstream，machine cxl=on，CXL-RP PASS+CXL-UP PASS+CXL-DN PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s152prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 CXL root port/switch 未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s152prod→KVM rig→门禁→演示 demo-s152.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s152/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §181.1 裁决（2026-12-24 收官）
**达成**：宿主单测 9/9；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默；过程 rig-diag1 make_ext2_root 须 sudo 定罪、rig-diag2 BAR0 假设证伪存档）；s152prod EFI aabd36e1c1facb38（7,894,528B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s152/（23 文件）。
- cxl-rp（8086:7075 class 06/04）：secbus=0x11 PASS（rig boot1+demo boot）。仅认领未做 HDM/热插拔。
- cxl-upstream（19e5:a128 class 06/04）：secbus=0x12 PASS（rig boot1+demo boot）。
- cxl-downstream（19e5:a129 class 06/04）：secbus=0x13 PASS（rig boot1+demo boot）。预登记 BAR0 非零假设被证伪——OVMF 不给 CXL bridge 分配 BAR0（客机读 0，QEMU info pci 试启面为 SeaBIOS 分配），机制修正为 secbus 为链路证据、bar0 照打印。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 60/60；o177 17/17。①未现身，确认实捕累计仍 21 例，挂账不变。判据未改。
**演示**：demo-s152.mp4 269031B、93 秒真屏实录（帧核验桌面），三 PASS 均在 demo boot 串口实证（demo 拓扑 rp→upstream→downstream→cxl-type3，type3 同 boot PASS），同步 GitHub demos/。下一步选项：P7 第四十八步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §182 阶段一百五十三：P7 第四十八步 pci-bridge、pcie-pci-bridge、i82801b11-bridge（用户 2026-12-24 22:40 亲口拍板）
### §182.0 预登记（落盘后不事后改）
**背景**：s152prod 基线（EFI aabd36e1c1facb38），fix29 定版，①确认实捕累计 21 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 -device help 全量 426 项实查＋试启 info pci）：pci-bridge 呈现 1b36:0001 PCI bridge（secbus=1、BAR0 64bit 256B）、pcie-pci-bridge 呈现 1b36:000e PCI bridge（secbus=2、BAR0 64bit 256B）、i82801b11-bridge 呈现 8086:244e PCI bridge（secbus=3、无 BAR）；pxb 不能挂 PCIe 总线（拒启定罪）本批不选；nec-usb-xhci/piix3-usb-uhci/usb-ehci 已被既有 xhci/uhci/ehci class 认领覆盖不重复选；xen-platform 需 Xen guest 本批不选（如实记），tpm 需 swtpm 宿主无。本批选 pci-bridge（标准 PCI 桥，VM 拓扑常用）+pcie-pci-bridge（PCIe 转 PCI 桥）+i82801b11-bridge（Intel 82801 PCI 桥，真机常见）。
**假设（待证伪）**：①pci-bridge：PCI 1b36:0001、class 06/04、header type 1，secondary bus 非零，[PCI-BRIDGE] PASS；无 1b36:0001 静默。仅认领不做热插拔/电源管理。②pcie-pci-bridge：PCI 1b36:000e、class 06/04、header type 1，secondary bus 非零，[PCIE-PCI-BR] PASS；无 1b36:000e 静默。③i82801b11-bridge：PCI 8086:244e、class 06/04、header type 1，secondary bus 非零，[I82801B11] PASS；无 8086:244e 静默。class/secbus 假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①pci_bridge.h/c（纯函数：id/class/secbus 判定）②pcie_pci_br.h/c（纯函数：id/class 判定）③i82801b11.h/c（纯函数：id/class 判定）④patch_s153_kernel 接线+build.py files ⑤宿主单测 test_s153_host。
**判据**：宿主单测全过；KVM rig qemu_s153_test（boot1: pci-bridge+pcie-pci-bridge+i82801b11-bridge，PCI-BRIDGE PASS+PCIE-PCI-BR PASS+I82801B11 PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s153prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 PCI 桥/真 Intel 82801 桥未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s153prod→KVM rig→门禁→演示 demo-s153.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s153/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §182.1 裁决（2026-12-24 收官）
**达成**：宿主单测 9/9；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默，首跑即通）；s153prod EFI d48d3eeeedd800bc（7,896,576B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s153/（19 文件）。
- pci-bridge（1b36:0001 class 06/04）：secbus=1 PASS（rig boot1+demo boot）。仅认领未做热插拔/电源管理。客机 bar0=0（OVMF 未分配，同 s152 CXL 桥形态），判据以 secbus 为据、bar0 照打印。
- pcie-pci-bridge（1b36:000e class 06/04）：secbus=2 PASS（rig boot1+demo boot）。
- i82801b11-bridge（8086:244e class 06/04）：secbus=3 PASS（rig boot1+demo boot）。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 59/60；o177 17/17。①未现身，确认实捕累计仍 21 例，挂账不变。判据未改。
**演示**：demo-s153.mp4 228369B、68.5 秒真屏实录（帧核验桌面 640x480/3990 色），三 PASS 均在 demo boot 串口实证（demo PCI 槽满省 am53c974/lsi53c810/mptsas1068，SCSI HBA rig 证据 s137 如实记），同步 GitHub demos/。下一步选项：P7 第四十九步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §183 阶段一百五十四：P7 第四十九步 pci-bridge-seat、ipoctal232、cxl-switch-mailbox-cci（督查发令自动衔接）
### §183.0 预登记（落盘后不事后改）
**背景**：s153prod 基线（EFI d48d3eeeedd800bc），fix29 定版，①确认实捕累计 21 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 -device help 全量实查＋试启 info pci/qtree）：pci-bridge-seat 呈现 1b36:000a PCI bridge；ipoctal232 挂 tpci200 IndustryPack 总线 tp0.0（s150 已座卡验 ID PROM，UART 功能未驱动）；cxl-switch-mailbox-cci 须 bus=ds0,target=us0（无 target 拒启 "Target not set" 定罪），呈现 19e5:a123、class 0C/0B（3083）；pxb 不能挂 PCIe 总线拒启本批不选；usb-redir 在 xhci 下客机未枚举（LS 无 companion，s153prod 串口无 device 行定罪）本批不选；pvpanic-pci/pcie-root-port 已被 s129/s149 class 认领覆盖不重复选；xen-platform 需 Xen guest 本批不选（如实记），tpm 需 swtpm 宿主无。本批选 pci-bridge-seat（multiseat PCI 桥认领）+ipoctal232（GE IP-Octal 232 八口 UART 功能面，补 s150 载卡 ID 面）+cxl-switch-mailbox-cci（CXL switch mailbox CCI 认领，补 s148/s152 CXL 拓扑面）。
**假设（待证伪）**：①pci-bridge-seat：PCI 1b36:000a、class 06/04、header type 1，secondary bus 非零，[PCI-BRIDGE-SEAT] PASS；无 1b36:000a 静默。仅认领不做热插拔/电源管理。②ipoctal232：tpci200 LAS 窗内 16C550 UART 通道 scratch 寄存器（+7）写 A5/5A 读回一致，通道数照打印，[IPOCTAL232] PASS；无 tpci200 静默。通道基址/步距假设不符时 rig diag 扫描转储定罪、机制修正如实记。③cxl-switch-mailbox-cci：PCI 19e5:a123、class 0C/0B，BAR0 照打印，[CXL-CCI] PASS；无 19e5:a123 静默。仅认领不发 mailbox 命令。class/BAR 假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①pci_bridge_seat.h/c（纯函数：id/class/secbus 判定）②ipoctal232.h/c（纯函数：scratch/通道判定）③cxl_cci.h/c（纯函数：id/class 判定）④patch_s154_kernel 接线+build.py files ⑤宿主单测 test_s154_host。
**判据**：宿主单测全过；KVM rig qemu_s154_test（boot1: pci-bridge-seat+tpci200/ipoctal232+pxb-cxl/cxl-rp/cxl-upstream/cxl-downstream/cxl-switch-mailbox-cci，PCI-BRIDGE-SEAT PASS+IPOCTAL232 PASS+CXL-CCI PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s154prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 multiseat 桥/真 IP-Octal 卡/真 CXL switch 未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s154prod→KVM rig→门禁→演示 demo-s154.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s154/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §183.1 裁决（2026-12-25 收官）
**达成**：宿主单测 8/8；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默；过程 rig 9/10 ipoctal 扫描窗证伪→diag 定罪→10/10，失败串口 rig-diag1 存档）；s154prod EFI 282e83071b947656（7,899,648B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s154/。
- pci-bridge-seat（1b36:000a class 06/04）：secbus=1 PASS（rig boot1+demo boot）。仅认领未做热插拔/电源管理。
- ipoctal232（tpci200 载卡）：预登记 LAS 窗扫描假设首版证伪（BAR2-5 off<0x800 无 UART，rig-diag1）；扩扫定罪 UART 簇在 BAR2 off 0x24F0 stride4（BAR3 别名 0x34F0），scratch A5/5A 往返+LSR THRE，hits=16 PASS（rig boot1）。diag 打印上限首版按 hits 计致串口洪泛（scratch-only 恒打印），改 diag_printed 计数封顶。demo 拓扑下 UART 窗未命中（scratch_only=16，BAR 分配随拓扑漂移），以 rig 串口证据为准如实记。
- cxl-switch-mailbox-cci（19e5:a123 class 0C/0B）：bus=19 bar0 非零 PASS（rig boot1+demo boot）。仅认领未发 mailbox 命令。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：首版 EFI（7b36328c）o153 三跑各 3/3、o215 58/60、o177 17/17；demo 扫描窗修正后最终 EFI（282e8307）整轮重跑 o153 三跑各 3/3、o215 56/60、o177 17/17，双结果均记。①两轮均未现身，确认实捕累计仍 21 例，挂账不变。判据未改。
**演示**：demo-s154.mp4 239055B、74.5 秒真屏实录（帧核验桌面），pci-bridge-seat/cxl-cci 两 PASS 在 demo boot 串口实证（demo 省 pci-bridge/pcie-pci-bridge/i82801b11-bridge 与 cxl-type3 槽位，rig 证据 s153/s148；ipoctal232 demo 未命中以 rig 证据为准），同步 GitHub demos/。下一步选项：P7 第五十步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §184 阶段一百五十五：P7 第五十步 i82801 LAN、isa-vga、isa-ide（督查发令自动衔接）
### §184.0 预登记（落盘后不事后改）
**背景**：s154prod 基线（EFI 282e83071b947656），fix29 定版，①确认实捕累计 21 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 备用机 QEMU 8.2.2 -device help 全量 426 项实查＋试启 info pci/qtree）：i82801 呈现 8086:2449 Ethernet（ICH2 集成 LAN，eepro100 仅认 1229/1209、e1000 表无 2449，未覆盖）；isa-vga 试启存活（VGA CRTC IO 面，PCI VGA 在场时静默避让）；isa-ide 试启存活、ide-hd 可挂 bus=ide0.0（ide.c 仅认 PCI class 0101，ISA 面未覆盖）；piix3-ide/piix4-ide/virtio-multitouch-pci/usb-bot 已被既有 class 认领覆盖不重复选；vmbus-bridge/hv-balloon/hv-syndbg 需 Hyper-V SynIC/VMBus 拒启本批不选；guest-loader/loader/x-pci-proxy-dev 需外部参数/fd 本批不选；xen-platform 需 Xen guest 本批不选（如实记），tpm 需 swtpm 宿主无。本批选 i82801 LAN（ICH2 集成网卡认领+SCB 面）+isa-vga（ISA VGA CRTC 认领）+isa-ide（ISA IDE IDENTIFY 面）。
**假设（待证伪）**：①i82801：PCI 8086:2449、class 02/00，IO BAR 非零，SCB status 照打印，[I82801-LAN] PASS；无 8086:2449 静默。仅认领不接 netdev 数据面。②isa-vga：无 PCI class 03/00 时 CRTC index/data（0x3D4/0x3D5 或 0x3B4/0x3B5 按 misc 0x3CC bit0）reg 0x0F 写 A5 读回一致并恢复原值，[ISA-VGA] PASS；PCI VGA 在场或 CRTC 不响应静默。仅认领不做 modeset。③isa-ide：status 0x1F7 非 FF/00，IDENTIFY（0xEC）DRQ 后读 256 word、model 字非空，[ISA-IDE] PASS；status 浮空 FF 静默。仅 IDENTIFY 不注册 block。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①i82801_lan.h/c（纯函数：id/class/iobar 判定）②isa_vga.h/c（纯函数：pci-vga 避让/CRTC 端口/读回判定）③isa_ide.h/c（纯函数：status/model 判定）④patch_s155_kernel 接线+build.py files ⑤宿主单测 test_s155_host。
**判据**：宿主单测全过；KVM rig qemu_s155_test（boot1: i82801+isa-vga（-vga none）+isa-ide/ide-hd，I82801-LAN PASS+ISA-VGA PASS+ISA-IDE PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s155prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 ICH2 LAN/真 ISA VGA/真 ISA IDE 未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s155prod→KVM rig→门禁→演示 demo-s155.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s155/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
**§184.0 机制修正（2026-12-25 rig-diag2 定罪）**：isa-vga 单独启动时 OVMF 无 GOP、内核 image returned 后 halted（串口存档 rig-diag2-serial.log），该候选不可验，换 loader（addr=0x3F000000 magic+tag 双 dword，门禁 1GiB 内存内、分配器低址向上不复用）；判据结构不变（boot1 三 PASS+SPLASH、boot2 静默），isa-vga 未达成如实记。
### §184.1 裁决（2026-12-25 收官）
**达成**：宿主单测 7/7；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默；过程 rig-diag1 make_ext2_root 须 sudo、rig-diag2 isa-vga 无 GOP 定罪存档）；s155prod EFI 5bbf59a854d809c3（7,901,696B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s155/（23 文件）。
- i82801 LAN（8086:2449 class 02/00）：io=6040 scb=0 PASS（rig boot1+demo boot）。仅认领未接 netdev 数据面。
- loader（addr=3F000000）：magic=A155C0DE tag=1550 PASS（rig boot1+demo boot）。isa-vga 本批未达成（无 GOP 不可验，机制修正见 §184.0）。
- isa-ide（0x1F0）：status=50 st=58 model0=5145 PASS（rig boot1+demo boot）。仅 IDENTIFY 未注册 block。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 run1/run2 各 3/3、run3 2/3（①冻结签名命中，T2 POST 未达）复跑 3/3，双结果均记；o215 59/60；o177 17/17。①确认实捕累计 22 例（本阶段 +1），挂账不变。判据未改。
**演示**：demo-s155.mp4 227558B、68 秒真屏实录（帧核验桌面），三 PASS 均在 demo boot 串口实证（demo 省 pci-bridge-seat/tpci200+ipoctal232 槽位，rig 证据 s154），同步 GitHub demos/。下一步选项：P7 第五十一步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §185 阶段一百五十六：P7 第五十一步 pxb、e1000-82544gc、isa-serial COM2（督查发令自动衔接）
### §185.0 预登记（落盘后不事后改）
**背景**：s155prod 基线（EFI 5bbf59a854d809c3），fix29 定版，①确认实捕累计 22 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 备用机 QEMU 8.2.2 -device help 全量 447 行实查＋试启 info pci/qtree）：pxb 在 q35 拒启（cannot reside on a PCIe bus 定罪）、在 i440fx（-machine pc）呈现 host bridge 1b36:0009（class 06/00）＋下游 PCI bridge 1b36:0001@bus32（pxb-pcie 1b36:000b 已 s151 认领、pxb 本体未覆盖）；e1000-82544gc 呈现 8086:100c，net.c e1000 ID 表 {100e,100f,1010,1075-1078,10d3} 无 100c 未覆盖（i8255x 全系 1229/1209、e1000-82545em 100f 已被既有表覆盖不重复选）；isa-serial COM2（index=1，0x2F8）serial.c 仅驱动 COM1 0x3F8 未覆盖；qxl 副卡与 qxl-vga 同为 1b36:0100、secondary-vga 与 bochs-display 同为 1234:1111 subclass80、AMDVI-PCI 与 amd-iommu 同为 1022:0000、AC97/virtio-rng/HDA class/i8042/RTC 已被既有认领覆盖不重复选；ivshmem-doorbell 须 chardev 且宿主无 ivshmem-server 本批不选；hyperv-testdev 写-only 无读回不可判存本批不选；xen-platform 需 Xen guest 本批不选（如实记），tpm 需 swtpm 宿主无。本批选 pxb（PCI expander host bridge 认领）+e1000-82544gc（82544GC 千兆网卡数据面，补 e1000 ID 表）+isa-serial COM2（第二 UART scratch 面）。
**假设（待证伪）**：①pxb：PCI 1b36:0009、class 06/00、header type 0，下游 bridge 1b36:0001 secondary bus 非零，[PXB] PASS；无 1b36:0009 静默。仅认领不做 NUMA/热插拔。②e1000-82544gc：8086:100c 被 e1000 后端认领（[NET] e1000 dev=0x0000100C）且 DHCP 10.0.2.15 通；无 100c 时该标记不出现。③isa-serial COM2：0x2F8 scratch（+7）写 A5/5A 读回一致、LSR THRE 置位，[ISA-SERIAL2] PASS；无 COM2 时 scratch 浮空 FF 静默。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①pxb.h/c（纯函数：id/class/secbus 判定）②e82544.h（纯函数：id 判定）+patch_s156_net（net.c ID 表加 0x100C，net.c 每轮 restore 故走补丁链）③isa_serial2.h/c（纯函数：base/scratch/LSR 判定）④patch_s156_kernel 接线+build.py files ⑤宿主单测 test_s156_host。
**判据**：宿主单测全过；KVM rig qemu_s156_test（boot1 q35: e1000-82544gc DHCP+isa-serial index=1，E1000-82544 PASS+DHCP+ISA-SERIAL2 PASS+SPLASH；boot2 q35: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默；boot3 i440fx: pxb bus_nr=32，PXB PASS+SPLASH）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s156prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 pxb 拓扑/真 82544GC/真 COM2 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s156prod→KVM rig→门禁→演示 demo-s156.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s156/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §185.1 裁决（2026-12-25 收官）
**达成**：宿主单测 8/8；KVM rig 13/13（boot1 e1000-82544 DHCP+COM2+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默，boot3 i440fx pxb+SPLASH，首跑即通；过程 build 链两处定罪：派生脚本全局 s155→s156 替换误伤 patch_s155 文件名、net.c 链后 e1000 ID 表为 {id,fam} 结构锚点修正，均存档）；s156prod EFI 28e728ee54a84198（7,903,232B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s156/。
- pxb（1b36:0009 class 06/00）：secbus=21（bus_nr=32 下游 bridge secondary=33）PASS（rig boot3 i440fx）。仅认领未做 NUMA/热插拔。q35 拒启 pxb，demo 省略以 rig 证据为准。
- e1000-82544gc（8086:100c）：[NET] e1000 dev=0x0000100C mac 与 rig 注入一致、DHCP 10.0.2.15 PASS（rig boot1+demo boot）。ID 表补 100c 走 patch_s156_net 补丁链。
- isa-serial COM2（0x2F8）：scratch A5/5A 往返、lsr=60 PASS（rig boot1+demo boot）。仅认领面未接中断/数据路径。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 59/60；o177 17/17。①未现身，确认实捕累计仍 22 例，挂账不变。判据未改。
**演示**：demo-s156.mp4 244277B、68.5 秒真屏实录（帧核验桌面 640x480/4012 色），e1000-82544/COM2 两 PASS 在 demo boot 串口实证（demo 省 i82801/isa-ide/loader 槽位 rig 证据 s155；pxb q35 拒启省略 rig boot3 证据），同步 GitHub demos/。下一步选项：P7 第五十二步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §186 阶段一百五十七：P7 第五十二步 ide-cf、mc146818rtc 第二 RTC、hda-micro（督查发令自动衔接）
### §186.0 预登记（落盘后不事后改）
**背景**：s156prod 基线（EFI 28e728ee54a84198），fix29 定版，①确认实捕累计 22 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 备用机 QEMU 8.2.2 -device help 全量 447 行实查＋试启 info pci）：i82550/i82562 呈现 8086:1209、i82557a 呈现 1229，均已被 eepro100 表覆盖不重复选；i2c-echo 已 s141 SMBus 自检覆盖；pcie-root-port 1b36:000c 已被 s149 class 认领覆盖；pxb-cxl 呈现 1b36:000b class 06/00 与 pxb-pcie 同 ID 同 class 已覆盖；vhost-vsock-pci 呈现 1af4:1053 与 virtio-vsock 同 ID 客机面已覆盖；ccid-card-emulated backend=nss-emulated 试启 vcard 初始化失败本批不选；isa-cirrus-vga 单独启动 OVMF 无 GOP、image returned halted（试启串口定罪，同 isa-vga）本批不选；tpm-tis 须 tpmdev、宿主无 swtpm；xen-platform 需 Xen guest 本批不选（如实记），hv-*/vmbus 需 Hyper-V 不选；ide-cf 挂 isa-ide 总线 ide0.0 试启接受；mc146818rtc 有 iobase 属性可作第二 RTC；hda-micro codec 含 ADC+mic pin（hda.c 只走 DAC/输出 pin，输入面未覆盖）。本批选 ide-cf（CompactFlash IDENTIFY 签名面，补 s155 isa-ide 硬盘面）+mc146818rtc 第二 RTC（0x72/0x73 BCD 时间面，补 rtc.c COM1 式单 RTC）+hda-micro（HDA codec ADC 输入面）。
**假设（待证伪）**：①ide-cf：isa-ide 主通道 IDENTIFY word0=0x848A（CF 签名）、model 字可打印，[IDE-CF] PASS；word0 非 848A（普通硬盘/无盘）静默。仅 IDENTIFY 不注册 block。②rtc2：0x72 索引/0x73 数据，regD VRT 置位、秒/分/时 BCD（或 regB DM=1 二进制）范围合法，[RTC2] PASS；浮空 FF 静默。仅读不写时间。③hda-micro：HDA 控制器 codec AFG 下 widget type=1（ADC）计数>=1，[HDA-MICRO] PASS；无 HDA/无 codec/无 ADC（hda-output）静默。仅认领不采音。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①ide_cf.h/c（纯函数：sig/model 判定）②rtc2.h/c（纯函数：BCD/范围/VRT 判定）③hda_micro.h/c（纯函数：widget type/ADC 计数判定，自带控制器复位+verb 面，init 链在 audio_init 前）④patch_s157_kernel 接线+build.py files ⑤宿主单测 test_s157_host。
**判据**：宿主单测全过；KVM rig qemu_s157_test（boot1: isa-ide+ide-cf+mc146818rtc iobase=0x72+ich9-intel-hda/hda-micro，IDE-CF PASS+RTC2 PASS+HDA-MICRO PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s157prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 CF 卡/真第二 RTC/真 HDA mic 未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s157prod→KVM rig→门禁→演示 demo-s157.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s157/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §186.1 裁决（2026-12-25 收官）
**达成**：宿主单测 14/14；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默，首跑即通；过程门禁首发 EV 目录 root 属主权限失败零测试、chown 后重跑，非结果）；s157prod EFI 3eb37bbb2ce95060（7,907,840B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s157/（15 文件）。
- ide-cf（isa-ide 主通道）：sig=848A model0=5145 PASS（rig boot1+demo boot）。仅 IDENTIFY 未注册 block。
- mc146818rtc 第二 RTC（0x72/0x73）：time=20:04:14 BCD b=02 d=80 PASS（rig boot1+demo boot）。仅读未写时间。
- hda-micro（ich9-intel-hda codec 1AF40032）：adc=1 inpin=1 PASS（rig boot1）。仅认领未采音；demo 为 hda-output codec 静默省略，rig 证据为准。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 60/60 满分；o177 17/17。①未现身，确认实捕累计仍 22 例，挂账不变。判据未改。
**演示**：demo-s157.mp4 245442B、68 秒真屏实录（帧核验桌面 640x480/2258 色），ide-cf/rtc2 两 PASS 在 demo boot 串口实证（hda-micro demo 省略 rig 证据），同步 GitHub demos/。下一步选项：P7 第五十三步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §187 阶段一百五十八：P7 第五十三步 ide-cd、isa-serial COM3、pvpanic ISA（督查发令自动衔接）
### §187.0 预登记（落盘后不事后改）
**背景**：s157prod 基线（EFI 3eb37bbb2ce95060），fix29 定版，①确认实捕累计 22 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 备用机 QEMU 8.2.2 -device help 全量 447 行实查＋试启 info qtree）：pvpanic ISA 试启接受、ioport=0x505 events=3（pvpanic.c s129 只认 PCI 1b36:0011，ISA/fw_cfg 面未覆盖）；isa-serial index=2 试启接受、iobase=0x3E8 irq=4（serial.c 只驱动 COM1、s156 认领 COM2 0x2F8，COM3 未覆盖）；ide-cd 挂 isa-ide 总线 ide158.0 试启接受（isa_ide s155/ide_cf s157 只做 IDENTIFY DEVICE 硬盘/CF 面，ATAPI PACKET 面未覆盖）；intel-hda/hda-duplex 已被 hda.c class 04/03 与 hda_micro ADC 面覆盖不重复选；usb-serial 已被 CDC-ACM 覆盖；pci-serial-4x 已被 pciserial2 0x0004 覆盖；xio3130-downstream 已被 x3130 覆盖；vfio-pci-igd-lpc-bridge 须占 00:1f.0 槽位本批不选；guest-loader 与 loader 内存面同族本批不选；xen-platform 需 Xen guest 本批不选（如实记），tpm 需 swtpm 宿主无。本批选 ide-cd（ISA IDE ATAPI IDENTIFY PACKET 面，主/从双探）+isa-serial COM3（第三 UART scratch 面）+pvpanic ISA（fw_cfg etc/pvpanic-port 认领面，不写 panic 事件）。
**假设（待证伪）**：①ide-cd：ISA IDE 主通道（0x1F0）选主/从后 LBA mid/high 签名 0x14/0xEB，IDENTIFY PACKET DEVICE（0xA1）DRQ 后 word0 高两位 10b（ATAPI）且设备类型位 12:8=5（CD），model 字可打印，[IDE-CD] PASS；签名非 EB14（硬盘/CF/无盘）静默。仅 IDENTIFY PACKET 不注册 block、不发 PACKET 命令。②isa-serial COM3：0x3E8 scratch（+7）写 A5/5A 读回一致、LSR THRE 置位，[ISA-SERIAL3] PASS；无 COM3 时 scratch 浮空 FF 静默。仅认领面不接中断/数据路径。③pvpanic ISA：fw_cfg 目录含 etc/pvpanic-port、读回 u16 端口 0x0505（字节回文、端序无关），[PVPANIC-ISA] PASS；无该文件静默。仅认领不写 panic 事件（写事件会触发 hypervisor panic 动作）。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①ide_cd.h/c（纯函数：签名/word0/model 判定）②isa_serial3.h/c（纯函数：base/scratch/LSR 判定）③pvpanic_isa.h/c（纯函数：fw_cfg 目录项/端口判定，自带 fw_cfg PIO 目录扫描）④patch_s158_kernel 接线+build.py files ⑤宿主单测 test_s158_host。
**判据**：宿主单测全过；KVM rig qemu_s158_test（boot1: isa-ide+ide-cd+isa-serial index=2+pvpanic，IDE-CD PASS+ISA-SERIAL3 PASS+PVPANIC-ISA PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s158prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 ATAPI CD/真 COM3/真 pvpanic ISA 未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s158prod→KVM rig→门禁→演示 demo-s158.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s158/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
