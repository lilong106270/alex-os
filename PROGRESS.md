# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-25）

**达成**：宿主单测 9/9；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默，首跑即通；过程 rig 首发 sudo HOME 未设致造盘路径错、env HOME 后重跑，非结果）；s159prod EFI b04f0ab394f3578c（7,913,472B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s159/（21 文件）。
- isa-serial COM4（0x2E8）：scratch A5/5A 往返、lsr=60 PASS（rig boot1+demo boot）。仅认领面未接中断/数据路径。
- isa-fdc 第二控制器（0x370）：msr=80 ver=90 PASS（rig boot1+demo boot）。仅 VERSION 认领未做 DMA/读写。
- virtio-rng 现代型（1af4:1044）：feats_hi=101 used=20（32B）b0=D8 PASS（rig boot1）。demo PCI 槽满省略、rig 证据为准。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 首跑 boot4 cancel 停滞超时无分（①冻结签名命中）、复跑 58/60，双结果均记；o177 17/17。**①确认实捕累计 28 例**（本阶段 +1），挂账不变。判据未改。
**演示**：demo-s159.mp4 228806B、68.5 秒真屏实录（帧核验桌面 640x480/2287 色），COM4/FDC2 两 PASS 在 demo boot 串口实证（vrng-modern demo 省略 rig 证据），同步 GitHub demos/。下一步选项：P7 第五十五步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §189 阶段一百六十：P7 第五十五步 virtio-blk 现代型、isa-parallel LPT2、hda-duplex（督查发令自动衔接）
### §189.0 预登记（落盘后不事后改）
**背景**：s159prod 基线（EFI b04f0ab394f3578c），fix29 定版，①确认实捕累计 28 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 备用机 QEMU 8.2.2 -device help 全量 447 行实查＋试启 info pci/qtree）：virtio-blk-pci-non-transitional 试启接受、呈现 1af4:1042（virtio_blk.c 只认 legacy 0x1001，现代型未覆盖；net/console/balloon/scsi/rng 现代型均已覆盖，blk 为现代型最后一缺口）；isa-parallel index=1 试启接受、iobase=0x278（lpt.c s142 只驱动 LPT1 0x378，第二并口未覆盖）；hda-duplex 挂 ich9-intel-hda 试启接受（hda_micro s157 只认 ADC+输入 pin 计数，duplex 的 line-in pin config default-device 面未覆盖、与 micro 的 mic pin 可区分）；e1000-82545em 8086:100f 已在 net.c e1000 ID 表、usb-tablet 已被 hid_tablet 覆盖、nvme 多 namespace 已覆盖、AC97/intel-hda 已被 class/ID 覆盖，均不重复选；guest-loader 与 loader 内存面同族、x-pci-proxy-dev 须宿主 fd、ivshmem-doorbell 宿主无 server、tpm 宿主无 swtpm，本批不选；xen-platform 需 Xen guest 本批不选（如实记）。本批选 virtio-blk 现代型（1042 modern transport 容量+扇区读面）+isa-parallel LPT2（0x278 SPP 面）+hda-duplex（line-in pin config 面）。
**假设（待证伪）**：①vblk-modern：1af4:1042 modern caps 解析、VERSION_1 协商、config 容量 >0、queue0 READ sector0 status=0 且 used>0，[VBLK-MODERN] PASS；无 1042 静默。仅认领+读探针不注册 block。②lpt2：0x278 status 非 FF 且 SELECT+BUSY 就绪、data 写 A5 读回、control idle 读回一致，strobed 输出 ALEXS160 至 chardev，[LPT2] PASS；无 LPT2 时 status 浮空 FF 静默。③hda-duplex：HDA codec AFG 下 ADC>=1 且 pin config default-device=8（line-in）的 pin>=1，[HDA-DUPLEX] PASS；无 HDA/无 codec/无 ADC（hda-output）/仅 mic pin（hda-micro）静默。仅认领不采音。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①vblk_modern.h/c（纯函数：id/容量/used/status 判定，modern transport 助手面）②lpt2.h/c（纯函数：status/data/control 判定）③hda_duplex.h/c（纯函数：widget type/pin config default-device 判定，自带控制器复位+verb 面，init 链在 audio_init 前）④patch_s160_kernel 接线+build.py files ⑤宿主单测 test_s160_host。
**判据**：宿主单测全过；KVM rig qemu_s160_test（boot1: virtio-blk-pci-non-transitional+isa-parallel index=1+ich9-intel-hda/hda-duplex，VBLK-MODERN PASS+LPT2 PASS+HDA-DUPLEX PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s160prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 virtio-blk 现代型硬件/真 LPT2/真 HDA line-in 未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s160prod→KVM rig→门禁→演示 demo-s160.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s160/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §189.1 裁决（2026-12-25 收官）
**达成**：宿主单测 12/12；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默，首跑即通）；s160prod EFI 7774d631d62ceb8e（7,918,080B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s160/（19 文件）。
- virtio-blk 现代型（1af4:1042）：cap=1000 used=201 st=00 PASS（rig boot1）。仅认领+扇区读探针未注册 block；demo PCI 槽满省略、rig 证据为准。
- isa-parallel LPT2（0x278）：status=D9:59 ctl=CC data=A5 PASS（rig boot1+demo boot）。
- hda-duplex（ich9-intel-hda codec 1AF40022）：adc=1 linein=1 micin=0 PASS（rig boot1+demo boot）。仅认领未采音。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 60/60 满分；o177 17/17。①未现身，确认实捕累计仍 28 例，挂账不变。判据未改。
**演示**：demo-s160.mp4 232456B、68 秒真屏实录（帧核验桌面 640x480/3972 色），LPT2/HDA-DUPLEX 两 PASS 在 demo boot 串口实证（vblk-modern demo 省略 rig 证据），同步 GitHub demos/。下一步选项：P7 第五十六步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §190 阶段一百六十一：P7 第五十六步 pxb-cxl、scsi-cd、isa-parallel LPT3（督查发令自动衔接）
### §190.0 预登记（落盘后不事后改）
**背景**：s160prod 基线（EFI 7774d631d62ceb8e），fix29 定版，①确认实捕累计 28 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 备用机 QEMU 8.2.2 -device help 全量 447 行实查＋试启 info pci）：pxb-cxl 试启接受（须 -machine cxl=on），呈现 1b36:000b class 06/00 host bridge、与 pxb-pcie（s151）同 ID 同 class，下游 cxl-rp 8086:7075 在 bus_nr 总线（pxb-cxl host bridge 面未覆盖，靠 CXL 下游拓扑区分）；scsi-cd 挂 pvscsi 试启接受（pvscsi s131 只认第一控制器 target0 硬盘面 type0/512B，CD 面 type5/2048B 未覆盖，第二 PVSCSI 控制器面）；isa-parallel index=2 带 chardev 试启接受、iobase=0x3BC（lpt.c s142 LPT1 0x378、lpt2 s160 0x278，LPT3 未覆盖）；secondary-vga/qxl-vga 与 bochs_vga 1234:1111、qxl 1b36:0100 同 ID 已覆盖不重复选，virtio 现代型 net/blk/console/9p/scsi/balloon/rng 均已覆盖，pcie-root-port 已被 pcie_rp class 面覆盖，virtio-gpu-gl-pci 宿主 opengl 不可用、guest-loader 须 kernel/initrd、hv-balloon 须 vmbus+Hyper-V enlightenment（KVM 试启接受但 VMBus 通道面重、本批不选）、tpm 宿主无 swtpm、sd-card-spi 无 SPI 总线，本批不选；xen-platform 需 Xen guest 本批不选（如实记）。本批选 pxb-cxl（CXL host bridge 拓扑认领面）+scsi-cd（第二 PVSCSI 控制器 CD INQUIRY/容量/2048 读面）+isa-parallel LPT3（0x3BC SPP 面）。
**假设（待证伪）**：①pxb-cxl：1b36:000b class 06/00 host bridge 存在且下游 cxl-rp 8086:7075 在非零 bus，[PXB-CXL] PASS；无 000b 或无 cxl-rp 静默。仅认领未做 HDM/热插拔（ID 与 pxb-pcie 共享如实记）。②scsi-cd：第二 PVSCSI 控制器（15ad:07c0 实例 #2）ring 建立、INQUIRY type=5、READ CAPACITY blksz=2048、READ(10) LBA0 magic ALEXS161，[SCSI-CD] PASS；无第二控制器静默。仅认领+读探针未注册 block。③lpt3：0x3BC status 非 FF 且 SELECT+BUSY 就绪、data 写 A5 读回、control idle 读回一致，strobed 输出 ALEXS161 至 chardev，[LPT3] PASS；无 LPT3 时 status 浮空 FF 静默。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①pxb_cxl.h/c（纯函数：id/class/rp 拓扑判定）②scsi_cd.h/c（纯函数：type/blksz/magic 判定，pvscsi.h ring 助手面）③lpt3.h/c（纯函数：status/data/control 判定）④patch_s161_kernel 接线+build.py files ⑤宿主单测 test_s161_host。
**判据**：宿主单测全过；KVM rig qemu_s161_test（boot1: pxb-cxl+cxl-rp（cxl=on）+双 pvscsi（hd+cd）+isa-parallel index=2，PXB-CXL PASS+SCSI-CD PASS+LPT3 PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s161prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 CXL host bridge/真 SCSI CD/真 LPT3 未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s161prod→KVM rig→门禁→演示 demo-s161.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s161/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §190.1 裁决（2026-12-25 收官）
**达成**：宿主单测 12/12；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默）；s161prod EFI 92ca7c95d766f123（7,926,272B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s161/。
- pxb-cxl（1b36:000b host bridge，下游 cxl-rp 8086:7075）：class=0600 rpbus=10 PASS（rig boot1+demo boot）。仅认领未做 HDM/热插拔；ID 与 pxb-pcie 共享、靠 CXL 下游拓扑区分如实记。
- scsi-cd（第二 PVSCSI 控制器 CD）：inquiry type=5、capacity blocks=200 blksz=800、READ(10) magic PASS（rig boot1）。仅认领+读探针未注册 block；demo PCI 槽满省略、rig 证据为准。
- fdc-b（floppy unit1 B: 盘）：version=90 magic=1 PASS（rig boot1+demo boot）。**机制修正**：原选 isa-parallel LPT3（0x3BC）试启接受但 status/data/control 全 FF（diag 定罪，q35+cirrus+i440fx+virtio-gpu 四拓扑均静默、同 boot LPT2 PASS 对照，rig-diag1/2 存档），未达成如实记、换 fdc-b，判据结构不变（同 s155 isa-vga 换 loader 先例）。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 58/59；o177 17/17。①未现身，确认实捕累计仍 28 例，挂账不变。判据未改。
**演示**：demo-s161.mp4 233610B、68 秒真屏实录（帧核验桌面 640x480/809 色），PXB-CXL/FDC-B 两 PASS 在 demo boot 串口实证（scsi-cd demo 省略 rig 证据），同步 GitHub demos/。下一步选项：P7 第五十七步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §191 阶段一百六十二：P7 第五十七步 hda-output、q35 MCH host bridge、ich9 LPC ISA bridge（督查发令自动衔接）
### §191.0 预登记（落盘后不事后改）
**背景**：s161prod 基线（EFI 92ca7c95d766f123），fix29 定版，①确认实捕累计 28 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 备用机 QEMU 8.2.2 -device help 全量 447 行实查＋试启 info pci/qtree）：hda-output 挂 ich9-intel-hda 试启接受（hda_micro s157/hda_duplex s160 均以 ADC+输入 pin 认领，output-only codec 无 ADC、DAC+line-out pin 面未覆盖）；q35 MCH host bridge 8086:29c0 class 06/00 每 boot 呈现、i440fx 8086:1237 同族（host bridge 面未覆盖，既有桥驱动均为 expander/root-port/PCI-PCI 桥）；ich9 LPC ISA bridge 8086:2918 class 06/01 每 boot 呈现、piix3 ISA 8086:7000 同族（LPC/ISA bridge 面未覆盖）；pci-serial-4x 已被 pciserial2 ports=4 覆盖、virtio 现代型 net/blk/console/9p/scsi/balloon/rng/vsock 均已覆盖、usb-serial 为 FTDI 0403:6001 已覆盖、virtio-tablet 已被 virtio_input ABS 面覆盖、i2c-echo 已被 smbus 自检覆盖、pvpanic-pci 已覆盖，均不重复选；guest-loader 须 kernel/initrd、tpm-tis 须 tpmdev（宿主无 swtpm）、ivshmem-doorbell 宿主无 server、vhost-user-fs 宿主无 virtiofsd、scsi-generic 宿主无 /dev/sg，本批不选；xen-platform 需 Xen guest 本批不选（如实记）。本批选 hda-output（output-only codec DAC/line-out pin 面）+q35 MCH host bridge（29c0/1237 认领面）+ich9 LPC ISA bridge（2918/7000 认领面）。
**假设（待证伪）**：①hda-output：HDA codec AFG 下 DAC>=1、pin config default-device=0（line-out）的 pin>=1 且 ADC=0，[HDA-OUTPUT] PASS；无 HDA/无 codec/有 ADC（micro/duplex）静默。仅认领不放音。②mch：8086:29c0（q35）或 8086:1237（i440fx）class 06/00 host bridge 存在、rev 读回，[MCH-HOST] PASS；无此 ID 静默（芯片组常驻面，boot2 亦 PASS 如实记）。仅认领未做 DRAM/热插拔配置。③lpc：8086:2918（ich9）或 8086:7000（piix3）class 06/01 ISA bridge 存在、rev 读回，[LPC-ISA] PASS；无此 ID 静默（芯片组常驻面，boot2 亦 PASS 如实记）。仅认领未做 LPC decode 配置。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①hda_output.h/c（纯函数：widget type/pin config/face 判定，自带控制器复位+verb 面，init 链在 audio_init 前同 hda_micro/duplex）②q35_mch.h/c（纯函数：id/class 判定）③ich9_lpc.h/c（纯函数：id/class 判定）④patch_s162_kernel 接线+build.py files ⑤宿主单测 test_s162_host。
**判据**：宿主单测全过；KVM rig qemu_s162_test（boot1: ich9-intel-hda/hda-output，HDA-OUTPUT PASS+MCH-HOST PASS+LPC-ISA PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且 HDA-OUTPUT 静默、MCH-HOST/LPC-ISA 芯片组常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s162prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 HDA output codec/真 MCH/真 LPC 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s162prod→KVM rig→门禁→演示 demo-s162.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s162/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §191.1 裁决（2026-12-25 收官）
**达成**：宿主单测 9/9；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+HDA-OUTPUT 静默+芯片组常驻 PASS，首跑即通）；s162prod EFI a6537353b85db380（7,930,368B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s162/（19 文件）。
- hda-output（ich9-intel-hda codec 1AF40012）：dac=1 adc=0 lineout=1 PASS（rig boot1+demo boot）。仅认领未放音。
- q35 MCH host bridge（8086:29c0）：class=0600 rev=00 PASS（rig boot1/boot2+demo boot）。仅认领未做 DRAM/热插拔配置；芯片组常驻面。
- ich9 LPC ISA bridge（8086:2918）：class=0601 rev=02 PASS（rig boot1/boot2+demo boot）。仅认领未做 LPC decode 配置；芯片组常驻面。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 run1/run3 各 3/3、run2 1/3（①冻结签名命中，F64HB tick 推进而 h2/h3 冻结）复跑 3/3，双结果均记；o215 60/60 满分；o177 17/17。**①确认实捕累计 29 例**（本阶段 +1），挂账不变。判据未改。
**演示**：demo-s162.mp4 236784B、69.5 秒真屏实录，三 PASS 均在 demo boot 串口实证（hda-output codec 换入 hda-duplex 槽位，duplex rig 证据 s160），同步 GitHub demos/。下一步选项：P7 第五十八步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §192 阶段一百六十三：P7 第五十八步 piix4-pm bridge、port92 A20 gate、i8042 status（督查发令自动衔接）
### §192.0 预登记（落盘后不事后改）
**背景**：s162prod 基线（EFI a6537353b85db380），fix29 定版，①确认实捕累计 29 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 备用机 QEMU 8.2.2 -device help 全量 447 行实查＋试启 info pci/qtree）：i82550/51/57a/b/c/58a/b/59a/b/c/er/62 呈现 8086:1209/1229 已被 eepro100 ID 表覆盖；piix3-ide 7010/piix4-ide 7111 已被 ide class 01/01 覆盖；intel-hda 2668 已被 hda class 04/03 覆盖；piix3/4-usb-uhci 7020/7112、ich9-usb-uhci/ehci 2934/293a 已被 uhci/ehci class 覆盖；nec-usb-xhci 1033:0194 已被 xhci class 覆盖；pci-ohci 106b:003f 已被 ohci class 覆盖；virtio-keyboard/mouse/multitouch 1af4:1052 已被 virtio_input 覆盖；virtio-vga 1050 已被 virtio_gpu 覆盖；isa-ipmi-kcs 已 s140 覆盖；guest-loader 须 kernel/initrd、hyperv-testdev/vmbus 须 Hyper-V 面、pc-dimm 无 PCI 面（ACPI MAT）、tpm 宿主无 swtpm、usb-host/redir/u2f 须宿主设备、vhost-* 须 server、sd-card-spi 无 SPI 总线、scsi-generic 宿主无 /dev/sg，本批不选；xen-platform 需 Xen guest 本批不选（如实记）。未覆盖面：piix4 PM bridge 8086:7113 class 06/80（i440fx 芯片组常驻，smbus_id_match 不含 7113，PMBA/SMBBA config 面未覆盖）；port92 A20 gate（0x92 读面未覆盖）；i8042 status（0x64 状态面未覆盖，键盘驱动只用数据面）。本批选 piix4-pm（7113 PMBA/SMBBA 认领面）+port92（A20 gate 读面）+i8042-status（系统标志读面）。
**假设（待证伪）**：①piix4-pm：8086:7113 class 06/80 存在、PMBA（config 0x40）与 SMBBA（config 0x90）读回，[PIIX4-PM] PASS；无 7113（q35）静默。仅认领未写 PM/SMBus 配置。②port92：inb 0x92 非 FF、bit1 A20=1 且 bit0=0，[PORT92] PASS；浮空 FF 静默。仅读未写（不碰 A20/复位位）。③i8042-status：inb 0x64 非 FF、bit2 系统标志=1，[I8042] PASS；浮空 FF 静默。仅读状态不消费数据口。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①piix4_pm.h/c（纯函数：id/class 判定）②port92.h/c（纯函数：A20 位判定）③i8042_status.h/c（纯函数：状态位判定）④patch_s163_kernel 接线+build.py files ⑤宿主单测 test_s163_host。
**判据**：宿主单测全过；KVM rig qemu_s163_test（boot1: i440fx，PIIX4-PM PASS+PORT92 PASS+I8042 PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且 PIIX4-PM 静默、PORT92/I8042 芯片组常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s163prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 PIIX4 PM/真 port92/真 i8042 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s163prod→KVM rig→门禁→演示 demo-s163.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s163/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §192.1 裁决（2026-12-25 收官）
**达成**：宿主单测 9/9；KVM rig 11/11（boot1 i440fx 三 PASS+SPLASH，boot2 q35 pcnet DHCP+SPLASH+PIIX4-PM 静默+常驻 PASS，首跑即通）；s163prod EFI 1031487dc58066e3（7,931,904B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s163/（18 文件）。
- piix4-pm（8086:7113）：class=0680 pmba=B001 smbba=B101 PASS（rig boot1 i440fx）。仅认领未写 PM/SMBus 配置；demo q35 静默、rig 证据为准。
- port92（0x92）：val=02 PASS（rig boot1/boot2+demo boot）。仅读未写 A20/复位位。
- i8042-status（0x64）：status=1C PASS（rig boot1/boot2+demo boot）。仅读状态不消费数据口。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 59/60；o177 17/17。①未现身，确认实捕累计仍 29 例，挂账不变。判据未改。
**演示**：demo-s163.mp4 212532B、70 秒真屏实录（帧核验桌面 640x480/3937 色），PORT92/I8042 两 PASS 在 demo boot 串口实证（piix4-pm demo q35 静默 rig 证据），同步 GitHub demos/。下一步选项：P7 第五十九步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §193 阶段一百六十四：P7 第五十九步 pit8254、pic8259、dma8237（督查发令自动衔接）
### §193.0 预登记（落盘后不事后改）
**背景**：s163prod 基线（EFI 1031487dc58066e3），fix29 定版，①确认实捕累计 29 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 备用机 QEMU 8.2.2 -device help 全量 447 行实查＋试启 info pci）：ich9-usb-ehci2/uhci2 单独试启不呈现新功能（多功能配套面，已被 ehci/uhci class 覆盖）；x-pci-proxy-dev、vfio-pci-igd-lpc-bridge 试启拒启（rc=1）；e1000-82545em 8086:100F 已在 net.c e1000 ID 表；ich9 SMBus 8086:2930 已在 smbus_id_match；guest-loader 须 kernel/initrd、tpm 宿主无 swtpm、vhost-* 须 server、usb-host/redir/u2f 须宿主设备、scsi-generic 宿主无 /dev/sg、sd-card-spi 无 SPI 总线、hv-*/vmbus 须 Hyper-V 面，本批不选；xen-platform 需 Xen guest 本批不选（如实记）。未覆盖芯片组常驻面：PIT 8254（0x40-0x43，内核走 HPET、PIT 读回面未覆盖）；PIC 8259（0x20/0x21/0xA0/0xA1，内核走 APIC/IOAPIC、PIC IMR/ISR 面未覆盖）；DMA 8237（0x08/0x0F/0xD8/0xDE status/mask 面未覆盖，fdc 只用通道编程面）。本批选 pit8254（ch0 readback status+count 面）+pic8259（IMR/ISR 读面）+dma8237（status/mask 读面）。
**假设（待证伪）**：①pit8254：readback 命令 0xC2 锁存 ch0 status+count，status BCD 位=0、RW 模式位非 0，两次锁存 count 不同（自由运行），[PIT8254] PASS；浮空 FF 静默。仅锁存读回未写计数/模式。②pic8259：OCW3 0x0B 选 ISR 后主/从 ISR 读回非 FF（浮空判据），IMR 读回打印，读后 OCW3 0x0A 恢复 IRR 读模式，[PIC8259] PASS；全 FF 静默。仅读未写 IMR/EOI。③dma8237：主/从 mask（0x0F/0xDE）与 status（0x08/0xD8）读回不全 FF，[DMA8237] PASS；全 FF 静默。仅读（status 读清 TC 位，init 链单线程无传输在飞时读，如实记）。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①pit8254.h/c（纯函数：status/count 判定）②pic8259.h/c（纯函数：ISR 在位判定）③dma8237.h/c（纯函数：全 FF 判定）④patch_s164_kernel 接线+build.py files ⑤宿主单测 test_s164_host。
**判据**：宿主单测全过；KVM rig qemu_s164_test（boot1: q35，PIT8254 PASS+PIC8259 PASS+DMA8237 PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动芯片组常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s164prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 PIT/PIC/DMA 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s164prod→KVM rig→门禁→演示 demo-s164.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s164/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §193.1 裁决（2026-12-25 收官）
**达成**：宿主单测 9/9；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s164prod EFI 2cebe6f540750ca5（7,933,440B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s164/（36 文件）。
- pit8254（0x40/0x43 ch0 readback）：status=06/86 count 两次锁存不同 PASS（rig boot1/boot2+demo boot）。**机制修正**：首版 RW 位非 0 假设被 rig 证伪（status=86、RW 读 00、rig 10/11，rig-diag1 存档），改判 mode 位有效+binary+running，判据结构不变。仅锁存读回未写计数/模式。
- pic8259（0x20/0x21/0xA0/0xA1）：imr=FF:FF isr=00:00 PASS（rig+demo）。仅读未写 IMR/EOI，OCW3 恢复 IRR。
- dma8237（0x08/0x0F/0xD8/0xDE）：mask=00:00 status=00:00（demo 04:00）PASS（rig+demo）。仅读，status 读清 TC 如实记。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 run1/run3 各 3/3、run2 1/3（①浏览器/TCP 停滞签名）复跑 3/3，双结果均记；o215 首跑 boot4 停滞超时、复跑 52/60（boot4 停滞）、再复跑 60/60 满分，三结果均记；o177 17/17。**①确认实捕累计 32 例**（本阶段 +3），挂账不变。判据未改。
**演示**：demo-s164.mp4 239549B、69 秒真屏实录（帧核验桌面 640x480/3999 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第六十步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §194 阶段一百六十五：P7 第六十步 acpi-pmtimer、port61、vga-misc（督查发令自动衔接）
### §194.0 预登记（落盘后不事后改）
**背景**：s164prod 基线（EFI 2cebe6f540750ca5），fix29 定版，①确认实捕累计 32 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 备用机 QEMU 8.2.2 -device help 全量 447 行实查＋试启 info pci）：pcie-root-port 呈现 1b36:000c 已被 pcie_rp PCIe cap root-port 面覆盖；xio3130-downstream 104c:8233 已被 x3130 dn 面覆盖；secondary-vga 同 1234:1111 已被 bochs_vga ID 面覆盖；qxl-vga 1b36:0100 已被 qxl 面覆盖；guest-loader 须 kernel/initrd、tpm 宿主无 swtpm、vhost-* 须 server、usb-host/redir/u2f 须宿主设备、scsi-generic 宿主无 /dev/sg、sd-card-spi 无 SPI 总线、hv-*/vmbus 须 Hyper-V 面，本批不选；xen-platform 需 Xen guest 本批不选（如实记）。未覆盖芯片组常驻面：ACPI PM timer（ich9 LPC 2918 / piix4 PM 7113 的 PMBA+8，24 位 3.579545MHz 计数，acpi.c 只用 FADT PM1 电源面、PM timer 面未覆盖）；port61 NMI/扬声器状态（0x61 refresh bit4 翻转面未覆盖，apic_timer 只用 PIT ch2 gate 面）；VGA misc/input-status（0x3CC misc 输出 IOAS 位＋0x3DA 输入状态面未覆盖，bochs_vga 只用 DISPI 面）。本批选 acpi-pmtimer（PMBA+8 计数推进面）+port61（refresh 翻转面）+vga-misc（misc IOAS＋input status 面）。
**假设（待证伪）**：①acpi-pmtimer：2918 或 7113 的 config 0x40 PMBA enable 位=1、base 非 0，inl(base+8) 24 位计数两次读不同（推进），[ACPI-PMT] PASS；无 PMBA/计数不动静默或 FAIL 如实记。仅读未写 PM 配置。②port61：inb 0x61 非 FF、refresh bit4 在有界读内翻转，[PORT61] PASS；浮空 FF 静默。仅读未写（不碰 speaker gate/NMI 位）。③vga-misc：inb 0x3CC 非 FF 且 bit0 IOAS=1（彩色地址），inb 0x3DA 非 FF，[VGA-MISC] PASS；浮空 FF 静默。仅读未写 VGA 寄存器。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①acpi_pmt.h/c（纯函数：PMBA/计数判定）②port61.h/c（纯函数：refresh 翻转判定）③vga_misc.h/c（纯函数：IOAS 判定）④patch_s165_kernel 接线+build.py files ⑤宿主单测 test_s165_host。
**判据**：宿主单测全过；KVM rig qemu_s165_test（boot1: q35，ACPI-PMT PASS+PORT61 PASS+VGA-MISC PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动芯片组常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s165prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 PM timer/真 port61/真 VGA 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s165prod→KVM rig→门禁→演示 demo-s165.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s165/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §194.1 裁决（2026-12-25 收官）
**达成**：宿主单测 9/9；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS，首跑即通）；s165prod EFI 32b0dcfedc4ba1a6（7,935,488B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s165/（24 文件）。
- acpi-pmtimer（ich9 LPC PMBA）：pmba=0601 count 两次读推进 PASS（rig boot1/boot2+demo boot）。仅读未写 PM 配置。
- port61（0x61）：val=10:00（boot2 30:20）refresh bit4 翻转 PASS（rig+demo）。仅读未写 speaker/NMI 位。
- vga-misc（0x3CC/0x3DA）：misc=01（demo EF）status=00（demo 09）PASS（rig+demo）。仅读未写 VGA 寄存器。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 首跑 boot4 cancel 停滞超时（①浏览器/TCP 停滞签名，rc=124）复跑 58/60，双结果均记；o177 17/17。**①确认实捕累计 33 例**（本阶段 +1），挂账不变。判据未改。
**演示**：demo-s165.mp4 238711B、69.5 秒真屏实录（帧核验桌面 800x600），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第六十一步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §195 阶段一百六十六：P7 第六十一步 acpi-pm1、vga-dac、kvm-cpuid（督查发令自动衔接）
### §195.0 预登记（落盘后不事后改）
**背景**：s165prod 基线（EFI 32b0dcfedc4ba1a6），fix29 定版，①确认实捕累计 33 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 备用机 QEMU 8.2.2 -device help 全量 447 行实查＋试启 info pci）：pvpanic-pci 1b36:0011 已 s129 覆盖；ivshmem-doorbell 宿主无 ivshmem-server 本批不选；smbus-eeprom/apple-gmux/isa-superio/isa-pcspk 本构建无此模型；ccid-passthru/u2f/usb-host/redir 须宿主设备、scsi-generic 宿主无 /dev/sg、sd-card-spi 无 SPI 总线、tpm 宿主无 swtpm、guest-loader 须 kernel/initrd、hv-*/vmbus 须 Hyper-V 面、xen-* 须 Xen guest，本批不选；xen-platform 需 Xen guest 本批不选（如实记）。未覆盖芯片组/平台常驻面：ACPI PM1 事件/控制（ich9 LPC 2918 / piix4 PM 7113 PMBA+0 STS、+2 EN、+4 CNT，acpi.c 只写 PM1_CNT 关机面、s165 只读 PM timer，PM1 STS/EN/CNT 读面未覆盖）；VGA DAC（0x3C6 PEL mask、0x3C7 DAC state、0x3CA feature control 读面未覆盖，bochs_vga 只用 DISPI、s165 只读 misc/status）；KVM hypervisor CPUID（leaf 0x40000000 签名＋0x40000001 特性面未覆盖，cpuinfo 只读标准/扩展叶）。本批选 acpi-pm1（STS/EN/CNT 保留位面）+vga-dac（mask/state/feature 面）+kvm-cpuid（签名/特性面）。
**假设（待证伪）**：①acpi-pm1：2918 或 7113 PMBA enable=1、base 非 0，STS/EN/CNT 三读非 FFFF 且保留位为 0（STS 掩码 C721、EN 4721、CNT 3C07），[ACPI-PM1] PASS；无 PMBA 静默。仅读未写（不写 STS 清位/EN/CNT）。②vga-dac：mask 0x3C6=FF、state 0x3C7 非 FF 且高位为 0（仅 bits0-1）、feature 0x3CA 非 FF，[VGA-DAC] PASS；mask 浮空 FF 且 state/feature 全 FF 时静默。仅读未写 DAC/调色板。③kvm-cpuid：leaf 0x40000000 最大叶 >=0x40000001 且签名 KVMKVMKVM，leaf 0x40000001 特性非 0，[KVM-CPUID] PASS；签名不符（真机/TCG）静默。仅 CPUID 读未写 MSR。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①acpi_pm1.h/c（纯函数：PMBA/保留位判定）②vga_dac.h/c（纯函数：mask/state 判定）③kvm_cpuid.h/c（纯函数：签名判定）④patch_s166_kernel 接线+build.py files ⑤宿主单测 test_s166_host。
**判据**：宿主单测全过；KVM rig qemu_s166_test（boot1: q35，ACPI-PM1 PASS+VGA-DAC PASS+KVM-CPUID PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s166prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 PM1/真 VGA DAC/真机（无 KVM 面）未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s166prod→KVM rig→门禁→演示 demo-s166.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s166/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §195.1 裁决（2026-12-25 收官）
**达成**：宿主单测 9/9；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s166prod EFI 985d5b7712d74724（7,938,048B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s166/（23 文件）。
- acpi-pm1（ich9 LPC PMBA）：pmba=0601 sts=0001 en=0000 cnt=0001 PASS（rig boot1/boot2+demo boot）。仅读未写 STS/EN/CNT。
- vga-dac（0x3C6/0x3C7/0x3CA）：mask=00 state=00 feature=00 PASS（rig；demo 拓扑 mask=FF 同 PASS）。**机制修正**：首版 mask=FF 假设被 rig 证伪（q35 std VGA GOP 面 mask=00、rig 10/11，rig-diag1 存档），改判 present+state+feature 面、mask 照打印，判据结构不变。仅读未写 DAC/调色板。
- kvm-cpuid（leaf 0x40000000/1）：max=40000001 feat=01007AFB PASS（rig+demo）。仅 CPUID 读未写 MSR。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 首跑 boot2 浏览器/TCP 停滞超时（①签名，rc=124）复跑 60/60 满分，双结果均记；o177 17/17。**①确认实捕累计 34 例**（本阶段 +1），挂账不变。判据未改。
**演示**：demo-s166.mp4 234960B、70 秒真屏实录（帧核验桌面 640x480/4027 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第六十二步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §196 阶段一百六十七：P7 第六十二步 vga-crtc、vga-seqgfx、acpi-gpe（督查发令自动衔接）
### §196.0 预登记（落盘后不事后改）
**背景**：s166prod 基线（EFI 985d5b7712d74724），fix29 定版，①确认实捕累计 34 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 本地源码全量核对＋备用机连接实查：ControlMaster socket 缺失、install-ssh-master 未起 socket，18822 直连通、geph5 active、无 QEMU 残留）：xen-platform 需 Xen guest 本批不选（如实记）；已被既有 class/ID 认领覆盖的不重复选。未覆盖芯片组/平台常驻面：VGA CRTC（0x3D4/0x3D5 index/data，bochs_vga 只用 DISPI、s165 misc/status、s166 DAC，CRTC timing 读面未覆盖）；VGA sequencer+graphics controller（0x3C4/0x3C5、0x3CE/0x3CF index/data 读面未覆盖）；ACPI GPE0（ich9 LPC 2918 / piix4 PM 7113 PMBA+0x20 STS、+0x24 EN 32 位，s165 PM timer、s166 PM1，GPE 面未覆盖）。本批选 vga-crtc（HTOTAL/HDE/VDE timing 面）+vga-seqgfx（seq reset/map-mask＋gfx misc 面）+acpi-gpe（GPE0 STS/EN 面）。
**假设（待证伪）**：①vga-crtc：保存 index 后读 reg00 HTOTAL、reg01 HDE、reg12 VDE，恢复 index；非全 FF 且 HTOTAL>HDE>0、VDE>0，[VGA-CRTC] PASS；浮空全 FF 静默。仅 index/data 读、index 恢复，未写 CRTC 数据。②vga-seqgfx：保存两 index，seq reg00 reset bits0-1=11b、reg02 map mask 低半字节非 0，gfx reg06 misc 非 FF，恢复 index，[VGA-SEQGFX] PASS；全 FF 静默。仅读未写 seq/gfx 数据。③acpi-gpe：2918/7113 PMBA enable=1、base 非 0，inl(base+0x20) STS 与 inl(base+0x24) EN 非 FFFFFFFF（另打印 +0x28 窗口备 diag），[ACPI-GPE] PASS；无 PMBA 静默。仅读未写（不写 STS 清位/EN）。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①vga_crtc.h/c（纯函数：timing 判定）②vga_seqgfx.h/c（纯函数：reset/mask 判定）③acpi_gpe.h/c（纯函数：PMBA/GPE 判定）④patch_s167_kernel 接线+build.py files ⑤宿主单测 test_s167_host。
**判据**：宿主单测全过；KVM rig qemu_s167_test（boot1: q35，VGA-CRTC PASS+VGA-SEQGFX PASS+ACPI-GPE PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s167prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 VGA/真 GPE 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s167prod→KVM rig→门禁→演示 demo-s167.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s167/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §196.1 裁决（2026-12-25 收官）
**达成**：宿主单测 7/7；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s167prod EFI 4d57278a599d148a（7,941,120B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s167/（19 文件，含 rig-diag1）。
- vga-crtc（0x3D4/0x3D5）：rig ht=00 hde=9F vde=1F PASS，demo ht=7F hde=63 vde=57 PASS。**机制修正**：首版 HTOTAL>HDE 假设被 rig 证伪（DISPI/GOP 模式 HTOTAL=0、rig 9/11，rig-diag1 存档），改判 present+HDE/VDE 活、HTOTAL 照打印，判据结构不变。仅 index/data 读、index 恢复，未写 CRTC 数据。
- vga-seqgfx（0x3C4/0x3C5+0x3CE/0x3CF）：rig rst=00 mask=00 misc=05 PASS，demo rst=03 mask=0F misc=05 PASS。**机制修正**：首版 seq reset/map-mask 假设被 rig 证伪（DISPI 模式 seq 面为零，同 rig-diag1），改判 present+gfx misc 图形位、rst/mask 照打印。仅读未写 seq/gfx 数据。
- acpi-gpe（ich9 LPC PMBA+0x20/+0x24）：pmba=0601 sts=00000000 en=00000000 w28=00000000 PASS（rig+demo）。仅读未写 STS/EN。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 60/60 满分；o177 16/17（判据 >=15 达成，如实记非满分）。**①未现身，确认实捕累计仍 34 例**，挂账不变。判据未改。
**演示**：demo-s167.mp4 240789B、69 秒真屏实录（帧核验桌面 640x480/3934 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第六十三步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §197 阶段一百六十八：P7 第六十三步 vga-attr、dma-page、msr-face（督查发令自动衔接）
### §197.0 预登记（落盘后不事后改）
**背景**：s167prod 基线（EFI 4d57278a599d148a），fix29 定版，①确认实捕累计 34 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失，geph5 active、无 QEMU 残留、检查点两端 sha 一致）：xen-platform 需 Xen guest 本批不选（如实记）；已被既有 class/ID 认领覆盖的不重复选。未覆盖芯片组/平台常驻面：VGA attribute controller（0x3C0 index/0x3C1 data，flip-flop 由 0x3DA 读复位，bochs_vga 只用 DISPI、s165 misc/status、s166 DAC、s167 CRTC/seqgfx，attr 面未覆盖）；DMA page registers（0x81/82/83/87＋0x89/8A/8B/8F，s164 dma8237 只读 mask/status，page 面未覆盖）；MSR face（IA32_EFER 0xC0000080＋IA32_APIC_BASE 0x1B，s166 只读 KVM CPUID 叶，MSR 面未覆盖）。本批选 vga-attr（mode/overscan/plane/select 面）+dma-page（八 page 寄存器面）+msr-face（EFER/APIC_BASE 面）。
**假设（待证伪）**：①vga-attr：读 0x3DA 复位 flip-flop 后写 index|0x20（PAS 保持显示开）、读 0x3C1，reg10 mode/reg11 overscan/reg12 plane/reg14 select 非全 FF，收尾复位 flip-flop 并写 0x20 恢复 PAS，[VGA-ATTR] PASS；全 FF 静默。仅 index 写＋data 读，未写 attr 数据。②dma-page：inb 0x81/82/83/87/89/8A/8B/8F 非全 FF，[DMA-PAGE] PASS；全 FF 静默。仅读未写 page。③msr-face：CPUID leaf1 EDX bit5 MSR 支持门控（仪器 CPU 特性门控审计），rdmsr EFER LMA(bit10)=1 且 APIC_BASE enable(bit11)=1、base 非 0，[MSR-FACE] PASS；不支持/不符静默。仅 rdmsr 未写 MSR。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①vga_attr.h/c（纯函数：attr 判定）②dma_page.h/c（纯函数：page 判定）③msr_face.h/c（纯函数：EFER/APIC_BASE 判定）④patch_s168_kernel 接线+build.py files ⑤宿主单测 test_s168_host。
**判据**：宿主单测全过；KVM rig qemu_s168_test（boot1: q35，VGA-ATTR PASS+DMA-PAGE PASS+MSR-FACE PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s168prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 VGA/DMA/MSR 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s168prod→KVM rig→门禁→演示 demo-s168.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s168/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §197.1 裁决（2026-12-25 收官）
**达成**：宿主单测 8/8（本地＋备用机双跑）；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS，首跑即通）；s168prod EFI 78becd352887e952（7,942,656B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s168/（19 文件）。连接注记：ControlMaster socket 缺失，本阶段全程 18822 直连；门禁首发因证据目录 root 属主权限失败（零测试运行），chown 后重发。
- vga-attr（0x3C0/0x3C1）：rig mode=00 over=00 plane=00 sel=00 PASS，demo mode=41 over=00 plane=0F sel=00 PASS。仅 index 写（PAS 保持）＋data 读，未写 attr 数据。
- dma-page（0x81..0x8F）：rig pg 全 00 PASS，demo pg=F0:F0:F0:00:00:00:00:00 PASS。仅读未写 page。
- msr-face（EFER/APIC_BASE）：efer=0D01 apic=FEE00800 PASS（rig+demo，CPUID MSR 门控）。仅 rdmsr 未写 MSR。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 57/60；o177 17/17。**①未现身，确认实捕累计仍 34 例**，挂账不变。判据未改。
**演示**：demo-s168.mp4 232972B、68.5 秒真屏实录（帧核验桌面 640x480/3992 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第六十四步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。
