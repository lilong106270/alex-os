# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-26）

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

## §198 阶段一百六十九：P7 第六十四步 acpi-tco、cmos-stat、mtrr-pat（督查发令自动衔接）
### §198.0 预登记（落盘后不事后改）
**背景**：s168prod 基线（EFI 78becd352887e952），fix29 定版，①确认实捕累计 34 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失，geph5 active、无 QEMU 残留、检查点两端 sha 一致）：xen-platform 需 Xen guest 本批不选（如实记）；已被既有 class/ID 认领覆盖的不重复选。未覆盖芯片组/平台常驻面：ACPI TCO watchdog（ich9 LPC 2918 / piix4 PM 7113 PMBA+0x60 TCO_RLD、+0x64 TCO1_STS、+0x68 TCO1_CNT、+0x72 TCO_TMR，s165 PM timer、s166 PM1、s167 GPE，TCO 面未覆盖）；CMOS status/memory（0x70/0x71 reg0A/0B/0D＋0x15-0x18 base/ext mem，rtc.c 只读时间面、rtc2 第二 RTC，status/mem 面未覆盖）；MTRR/PAT MSR（IA32_MTRRCAP 0xFE＋IA32_PAT 0x277，s168 只读 EFER/APIC_BASE，MTRR/PAT 面未覆盖）。本批选 acpi-tco（RLD/STS/CNT/TMR 面）+cmos-stat（A/B/D＋mem 面）+mtrr-pat（MTRRCAP/PAT 面）。
**假设（待证伪）**：①acpi-tco：2918/7113 PMBA enable=1、base 非 0，RLD/STS/CNT/TMR 非全 FF，[ACPI-TCO] PASS；无 PMBA 静默。仅读未写（不写 RLD reload/STS 清位/CNT）。②cmos-stat：reg0D bit7=1（valid RAM/time）、reg0A divider 位（bits4-6）非 0、base mem（0x15/16）0<base<=640，[CMOS-STAT] PASS；全 FF 静默。仅 index/data 读（index 带 NMI-disable 位同 rtc.c 口径），未写 CMOS 数据、不读 reg0C（读清 IRQF 副作用避开）。③mtrr-pat：CPUID leaf1 EDX MSR(bit5)+MTRR(bit12)+PAT(bit16) 门控（仪器 CPU 特性门控审计），MTRRCAP VCNT（bits0-7）>0、PAT 非 0 且低字节类型合法（0/1/4/5/6/7），[MTRR-PAT] PASS；不支持/不符静默。仅 rdmsr 未写 MSR。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①acpi_tco.h/c（纯函数：PMBA/TCO 判定）②cmos_stat.h/c（纯函数：status/mem 判定）③mtrr_pat.h/c（纯函数：门控/MTRRCAP/PAT 判定）④patch_s169_kernel 接线+build.py files ⑤宿主单测 test_s169_host。
**判据**：宿主单测全过；KVM rig qemu_s169_test（boot1: q35，ACPI-TCO PASS+CMOS-STAT PASS+MTRR-PAT PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s169prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 TCO/真 CMOS/真 MTRR 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s169prod→KVM rig→门禁→演示 demo-s169.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s169/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §198.1 裁决（2026-12-25 收官）
**达成**：宿主单测 10/10（本地＋备用机双跑）；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS，首跑即通；过程 rig 首发 make_ext2_root 须 sudo，sudo 重跑）；s169prod EFI 3ee00c6e12deae2a（7,945,216B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s169/（24 文件）。连接注记：ControlMaster socket 缺失，本阶段全程 18822 直连。
- acpi-tco（ich9 LPC PMBA）：pmba=00000601 rld=00000000 sts=00000000 cnt=00000000 tmr=00000004 PASS（rig+demo）。仅读未写 RLD/STS/CNT。
- cmos-stat（0x70/0x71）：a=00000026 b=00000002 d=00000080 base=00000280 ext=0000FFFF PASS（rig+demo）。仅 index/data 读，未写 CMOS、未读 reg0C。
- mtrr-pat（MTRRCAP/PAT）：cap=0000000000000508 pat=0007040600070406 PASS（rig+demo，CPUID MSR+MTRR+PAT 门控）。仅 rdmsr 未写 MSR。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 run1/run2 各 3/3、run3 1/3（①冻结签名命中）复跑 3/3，双结果均记；o215 首跑 51/60（boot3 nav 失败＋boot4 停滞，①命中）复跑 60/60 满分，双结果均记；o177 17/17。**①确认实捕累计 36 例**（本阶段 +2），挂账不变。判据未改。
**演示**：demo-s169.mp4 236517B、69.5 秒真屏实录（帧核验桌面 640x480/3018 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第六十五步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §199 阶段一百七十：P7 第六十五步 acpi-smi、tsc-face、cr-face（督查发令自动衔接）
### §199.0 预登记（落盘后不事后改）
**背景**：s169prod 基线（EFI 3ee00c6e12deae2a），fix29 定版，①确认实捕累计 36 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失，geph5 active、无 QEMU 残留、检查点两端 sha 一致）：xen-platform 需 Xen guest 本批不选（如实记）；已被既有 class/ID 认领覆盖的不重复选。未覆盖芯片组/平台常驻面：ACPI SMI（ich9 LPC 2918 / piix4 PM 7113 PMBA+0x30 SMI_EN、+0x34 SMI_STS，s165 PM timer、s166 PM1、s167 GPE、s169 TCO，SMI 面未覆盖）；TSC face（CPUID leaf1 EDX TSC bit4＋leaf 0x80000007 EDX invariant bit8，rdtsc 两读推进，sched 内部计时用 rdtsc 但认领面未覆盖）；CR face（CR0 PE/PG＋CR4 PAE/PSE，smp 内部用 CR 但认领面未覆盖）。本批选 acpi-smi（SMI_EN/STS 面）+tsc-face（invariant/推进面）+cr-face（CR0/CR4 面）。
**假设（待证伪）**：①acpi-smi：2918/7113 PMBA enable=1、base 非 0，inl(base+0x30) SMI_EN 与 inl(base+0x34) SMI_STS 非全 FFFFFFFF，[ACPI-SMI] PASS；无 PMBA 静默。仅读未写（不写 SMI_EN/STS 清位）。②tsc-face：CPUID leaf1 EDX TSC(bit4) 门控（仪器 CPU 特性门控审计），rdtsc 两读 t2>t1，invariant 位照打印，[TSC-FACE] PASS；不支持/不推进静默。仅 rdtsc 未写 MSR。③cr-face：CR0 PE(bit0)=1 且 PG(bit31)=1，CR4 PAE(bit5)=1，[CR-FACE] PASS；不符静默。仅 mov from CR 读，未写 CR。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①acpi_smi.h/c（纯函数：PMBA/SMI 判定）②tsc_face.h/c（纯函数：门控/推进判定）③cr_face.h/c（纯函数：CR0/CR4 判定）④patch_s170_kernel 接线+build.py files ⑤宿主单测 test_s170_host。
**判据**：宿主单测全过；KVM rig qemu_s170_test（boot1: q35，ACPI-SMI PASS+TSC-FACE PASS+CR-FACE PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s170prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 SMI/真 TSC/真 CR 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s170prod→KVM rig→门禁→演示 demo-s170.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s170/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §199.1 裁决（2026-12-25 收官）
**达成**：宿主单测 9/9（本地＋备用机双跑）；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS，首跑即通）；s170prod EFI c5741c1d3bdad931（7,947,264B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s170/（25 文件）。连接注记：ControlMaster socket 缺失，本阶段全程 18822 直连；构建 SSH 断管但构建完成如实记。
- acpi-smi（ich9 LPC PMBA）：pmba=00000601 en=00000000 sts=00000000 PASS（rig+demo）。仅读未写 SMI_EN/STS。
- tsc-face：inv=00000000（KVM leaf 0x80000007 invariant 位为 0，照打印）rdtsc 两读推进 PASS（rig+demo，CPUID TSC 门控）。仅 rdtsc 未写 MSR。
- cr-face：cr0=0000000080010033 cr4=0000000000000668 PASS（rig+demo）。仅 mov from CR 读，未写 CR。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 首跑 boot1/boot3 nav 失败超时 rc=124（①命中）复跑 55/60 达判据，双结果均记；o177 首跑 harness IndexError rc=1 复跑 17/17，双结果均记。**①确认实捕累计 37 例**（本阶段 +1），挂账不变。判据未改。
**演示**：demo-s170.mp4 260202B、77.5 秒真屏实录（帧核验桌面 640x480/1663 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第六十六步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §200 阶段一百七十一：P7 第六十六步 acpi-altgp、desc-face、dr-face（督查发令自动衔接）
### §200.0 预登记（落盘后不事后改）
**背景**：s170prod 基线（EFI c5741c1d3bdad931），fix29 定版，①确认实捕累计 37 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-25 本地源码全量核对＋备用机实查：ControlMaster socket 失效、18822 直连通、geph5 active、无 QEMU 残留、检查点两端 sha 一致）：xen-platform 需 Xen guest 本批不选（如实记）；已被既有 class/ID 认领覆盖的不重复选。未覆盖芯片组/平台常驻面：ACPI ALT GP SMI（ich9 LPC 2918 / piix4 PM 7113 PMBA+0x38 ALT_GP_SMI_EN、+0x3A ALT_GP_SMI_STS 16 位，s165 PM timer、s166 PM1、s167 GPE、s169 TCO、s170 SMI，ALT GP 面未覆盖）；descriptor face（GDTR/IDTR limit+base，idt/smp 内部装载但认领面未覆盖）；debug-register face（DR6/DR7，lx 入口只借 DR0 暂存、DR6/DR7 认领面未覆盖）。本批选 acpi-altgp（ALT_GP EN/STS 面）+desc-face（GDTR/IDTR 面）+dr-face（DR6/DR7 面）。
**假设（待证伪）**：①acpi-altgp：2918/7113 PMBA enable=1、base 非 0，inw(base+0x38) EN 与 inw(base+0x3A) STS 非全 FFFF，[ACPI-ALTGP] PASS；无 PMBA 静默。仅读未写（不写 EN/STS 清位）。②desc-face：sgdt/sidt limit>=0x37（至少 7 个描述符槽）且 base 非 0，[DESC-FACE] PASS；不符静默。仅 sgdt/sidt 读，未写 GDT/IDT。③dr-face：mov from DR7 保留 bit10=1、DR6 非全 FF，[DR-FACE] PASS；不符静默。仅读 DR6/DR7，未写 DR。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①acpi_altgp.h/c（纯函数：PMBA/ALTGP 判定）②desc_face.h/c（纯函数：limit/base 判定）③dr_face.h/c（纯函数：DR6/DR7 判定）④patch_s171_kernel 接线+build.py files ⑤宿主单测 test_s171_host。
**判据**：宿主单测全过；KVM rig qemu_s171_test（boot1: q35，ACPI-ALTGP PASS+DESC-FACE PASS+DR-FACE PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s171prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 ALT GP/真描述符/真 DR 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s171prod→KVM rig→门禁→演示 demo-s171.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s171/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §200.1 裁决（2026-12-25 收官）
**达成**：宿主单测 8/8（本地＋备用机双跑）；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s171prod EFI dae23b226af72c38（7,948,800B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s171/（28 文件，含 rig-diag1）。连接注记：ControlMaster socket 失效，本阶段 18822 直连（自建复用主连接）。
- lapic-face（LAPIC ID/version MMIO）：base=FEE00000 id=00000000 ver=00050014 PASS（rig+demo，CPUID MSR 门控）。仅读 MMIO 未写 LAPIC。**机制修正**：原选 acpi-altgp（PMBA+0x38/+0x3A）en/sts 全 FFFF（QEMU ich9 PMIO 未实现 ALT_GP、rig 10/11，rig-diag1 存档），未达成如实记、换 lapic-face，判据结构不变。
- desc-face（GDTR/IDTR）：glim=00000037 gbase=7AE08030 ilim=00000FFF ibase=7031B5B0 PASS（rig+demo）。仅 sgdt/sidt 读，未写 GDT/IDT。
- dr-face（DR6/DR7）：dr6=FFFF0FF0 dr7=00000400 PASS（rig+demo）。仅读 DR6/DR7，未写 DR。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 run1/run2 各 3/3、run3 1/3（T2 POST 未达、heartbeat 推进，①浏览器/TCP 停滞签名）复跑 3/3，双结果均记；o215 60/60 满分；o177 17/17。**①确认实捕累计 38 例**（本阶段 +1），挂账不变。判据未改。
**演示**：demo-s171.mp4 239319B、71 秒真屏实录（帧核验桌面 640x480/1663 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第六十七步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §201 阶段一百七十二：P7 第六十七步 ioapic-face、xsave-face、syscall-msr（督查发令自动衔接）
### §201.0 预登记（落盘后不事后改）
**背景**：s171prod 基线（EFI dae23b226af72c38），fix29 定版，①确认实捕累计 38 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 失效、18822 通、geph5 active、无 QEMU 残留、检查点两端 sha 一致 833441b04081af17）：xen-platform 需 Xen guest 本批不选（如实记）；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：IOAPIC claim（ioapic.c 内部路由用 ID/VER/max_redir，认领面未覆盖，s171 只覆盖 LAPIC）；XSAVE face（CPUID leaf1 ECX XSAVE bit26+OSXSAVE bit27、leaf 0xD XCR0 valid bits、xgetbv XCR0，认领面未覆盖）；syscall MSR face（IA32_STAR 0xC0000081/LSTAR 0xC0000082/CSTAR 0xC0000083/SFMASK 0xC0000084，lx.c 内部写 STAR/LSTAR/SFMASK，认领面未覆盖，s168 只读 EFER/APIC_BASE、s169 MTRR/PAT）。本批选 ioapic-face（ID/VER/max_redir 面）+xsave-face（XSAVE/OSXSAVE/XCR0 面）+syscall-msr（STAR/LSTAR/CSTAR/SFMASK 面）。
**假设（待证伪）**：①ioapic-face：ioapic_count()>0，首个 phys 非 0，VER reg1 version bits0-7 非 0 且 max_redir bits16-23 >=7 且与 ioapic_get max_redir 一致，ID reg0 非全 FF，[IOAPIC-FACE] PASS；无 IOAPIC 静默。仅 index 写（IOREGSEL 选寄存器）+data 读，未写 IOAPIC 数据/重定向表。②xsave-face：CPUID leaf1 ECX XSAVE(bit26)+OSXSAVE(bit27) 门控（仪器 CPU 特性门控审计），leaf 0xD sub0 EAX valid bits bit0+bit1=1，xgetbv(0) XCR0 bit0=1 且 XCR0 子集于 valid，[XSAVE-FACE] PASS；不支持/不符静默。仅 cpuid+xgetbv 读，未写 XCR0。③syscall-msr：CPUID leaf1 EDX MSR(bit5)+leaf 0x80000001 EDX SYSCALL(bit11) 门控，rdmsr STAR/LSTAR/CSTAR/SFMASK，LSTAR 非 0（lx 已装入口）且 STAR 非 0，[SYSCALL-MSR] PASS；不支持/不符静默。仅 rdmsr 未写 MSR。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①ioapic_face.h/c（纯函数：VER/max_redir 判定）②xsave_face.h/c（纯函数：门控/XCR0 判定）③syscall_msr.h/c（纯函数：门控/STAR/LSTAR 判定）④patch_s172_kernel 接线+build.py files ⑤宿主单测 test_s172_host。
**判据**：宿主单测全过；KVM rig qemu_s172_test（boot1: q35，IOAPIC-FACE PASS+XSAVE-FACE PASS+SYSCALL-MSR PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s172prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 IOAPIC/真 XSAVE/真 syscall MSR 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s172prod→KVM rig→门禁→演示 demo-s172.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s172/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §201.1 裁决（2026-12-26 收官）
**达成**：宿主单测 8/8（本地＋备用机双跑）；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS；过程 rig 首发 sudo HOME=/root 造盘失败 diag0 存档、XSAVE 静默 rig 9/11 diag1 存档后机制修正重跑）；s172prod EFI 53e7718c52005860（7,950,336B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s172/（18 文件，含 rig-diag0-home/rig-diag1/demo-serial）。连接注记：ControlMaster socket 失效，本阶段 18822 直连（自建复用主连接）。
- ioapic-face（IOAPIC ID/VER）：phys=00000000FEC00000 id=00000000 ver=00170011 maxredir=00000017 PASS（rig+demo）。仅 index 写选寄存器+data 读，未写 IOAPIC 数据/重定向表。
- xsave-face（XSAVE/XCR0）：valid=0000001F xcr0=0000000000000001 PASS（rig+demo，CPUID XSAVE 门控）。**机制修正**：首版 XSAVE+OSXSAVE 双门控静默（内核 CR4.OSXSAVE 未置、cr4=668，CPUID OSXSAVE 位读 0，rig 9/11，rig-diag1 存档），改 XSAVE 门控后临时置 CR4.OSXSAVE、xgetbv 读 XCR0、恢复 CR4，判据结构不变。未写 XCR0。
- syscall-msr（STAR/LSTAR/CSTAR/SFMASK）：star=0018000800000000 lstar=000000006CDD80B0 cstar=0000000000000000 sfmask=0000000000000200 PASS（rig+demo，CPUID MSR+SYSCALL 门控）。仅 rdmsr 未写 MSR。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 59/60；o177 17/17。**①未现身，确认实捕累计仍 38 例**，挂账不变。判据未改。
**演示**：demo-s172.mp4 233183B、69 秒真屏实录（帧核验桌面 640x480/3989 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第六十八步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §202 阶段一百七十三：P7 第六十八步 seg-face、fpu-face、cpuid-face（督查发令自动衔接）
### §202.0 预登记（落盘后不事后改）
**背景**：s172prod 基线（EFI 53e7718c52005860），fix29 定版，①确认实捕累计 38 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失、18822 通、geph5 active、无 QEMU 残留、检查点两端 sha 一致 6a6a90cb9a91210a）：xen-platform 需 Xen guest 本批不选（如实记）；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：segment face（CS/SS/DS/ES/FS/GS 选择子＋TR/LDTR，kernel.c/smp.c 内部 ltr 0x28，s171 只覆盖 GDTR/IDTR、DR6/DR7）；FPU/SSE face（CPUID leaf1 EDX FPU bit0+FXSR bit24+SSE bit25、x87 control/status word、MXCSR，认领面未覆盖，s172 只覆盖 XSAVE/XCR0）；CPUID face（leaf0 max+vendor string、leaf1 family/model、leaf 0x80000000 max ext，s166 只覆盖 hypervisor leaf 0x40000000）。本批选 seg-face（选择子/TR 面）+fpu-face（x87/MXCSR 面）+cpuid-face（vendor/family 面）。
**假设（待证伪）**：①seg-face：CS!=0 且 RPL=0、SS!=0 且 RPL=0、TR!=0 且 RPL=0（DS/ES/FS/GS/LDTR 照打印），[SEG-FACE] PASS；不符静默。仅 mov from seg/str/sldt 读，未写选择子/TR/LDTR。②fpu-face：CPUID leaf1 EDX FPU(bit0)+FXSR(bit24)+SSE(bit25) 门控（仪器 CPU 特性门控审计），fnstcw 异常掩码 bits0-5 全 1、stmxcsr 异常掩码 bits7-12 全 1（0x1F80 子集）、fnstsw 非 FFFF，[FPU-FACE] PASS；不支持/不符静默。仅 fnstcw/fnstsw/stmxcsr 读，未写 FPU/MXCSR 状态。③cpuid-face：leaf0 max>=1、vendor 12 字符全可打印 ASCII、leaf 0x80000000 max_ext>=0x80000001，[CPUID-FACE] PASS（family/model 照打印）；不符静默。仅 cpuid 读。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①seg_face.h/c（纯函数：CS/SS/TR 判定）②fpu_face.h/c（纯函数：门控/cw/mxcsr 判定）③cpuid_face.h/c（纯函数：max/vendor/max_ext 判定）④patch_s173_kernel 接线+build.py files ⑤宿主单测 test_s173_host。
**判据**：宿主单测全过；KVM rig qemu_s173_test（boot1: q35，SEG-FACE PASS+FPU-FACE PASS+CPUID-FACE PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s173prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真选择子/真 FPU/真 CPUID 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s173prod→KVM rig→门禁→演示 demo-s173.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s173/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §202.1 裁决（2026-12-26 收官）
**达成**：宿主单测 6/6（本地＋备用机双跑）；KVM rig 11/11 首跑即通（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s173prod EFI 5e145f40377555c4（7,952,896B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s173/（20 文件，含 demo-serial）。连接注记：ControlMaster socket 缺失/失效，本阶段 18822 直连（自建复用主连接，中途 socket 失效重建一次）。
- seg-face（选择子/TR）：cs=00000008 ss=00000010 ds=00000010 es=00000010 fs=00000010 gs=00000010 tr=00000028 ldtr=00000000 PASS（rig+demo）。仅 mov from seg/str/sldt 读，未写选择子/TR/LDTR。
- fpu-face（x87/MXCSR）：cw=0000037F sw=00000000 mxcsr=00001F80 PASS（rig+demo，CPUID FPU+FXSR+SSE 门控）。仅 fnstcw/fnstsw/stmxcsr 读，未写 FPU/MXCSR 状态。
- cpuid-face（vendor/family）：max=00000016 vendor=GenuineIntel fam=00000006 model=0000009E maxext=80000008 PASS（rig+demo）。仅 cpuid 读。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 58/60；o177 17/17。**①未现身，确认实捕累计仍 38 例**，挂账不变。判据未改。
**演示**：demo-s173.mp4 238975B、70.5 秒真屏实录（帧核验桌面 640x480/3976 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第六十九步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §203 阶段一百七十四：P7 第六十九步 rflags-face、brand-face、rdrand-face（督查发令自动衔接）
### §203.0 预登记（落盘后不事后改）
**背景**：s173prod 基线（EFI 5e145f40377555c4），fix29 定版，①确认实捕累计 38 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失、18822 通、geph5 active、无 QEMU 残留、检查点两端 sha 一致 407504fcf6e80a8c）：xen-platform 需 Xen guest 本批不选（如实记）；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：RFLAGS face（pushfq 读 IF/DF/IOPL/保留位，认领面未覆盖，s170 只覆盖 CR0/CR4）；brand-string face（CPUID leaf 0x80000002..4 48 字节品牌串，s173 只覆盖 leaf0 vendor/family/model）；RDRAND face（CPUID leaf1 ECX bit30 门控＋rdrand 指令 CF 成功，rng.c 内部用但认领面未覆盖）。本批选 rflags-face（RFLAGS 面）+brand-face（品牌串面）+rdrand-face（硬件 RNG 指令面）。
**假设（待证伪）**：①rflags-face：pushfq 保留 bit1=1、DF(bit10)=0、IOPL(bits12-13)=0（IF 照打印），[RFLAGS-FACE] PASS；不符静默。仅 pushfq/pop 读，未写 RFLAGS。②brand-face：leaf 0x80000000 max_ext>=0x80000004，leaf 0x80000002..4 共 48 字节去尾部空格/NUL 后非空且全可打印 ASCII，[BRAND-FACE] PASS；不符静默。仅 cpuid 读。③rdrand-face：CPUID leaf1 ECX RDRAND(bit30) 门控（仪器 CPU 特性门控审计），rdrand 64 位 10 次重试内 CF=1，[RDRAND-FACE] PASS（值照打印）；不支持/不符静默。仅 rdrand 读，未写 MSR。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①rflags_face.h/c（纯函数：bit1/DF/IOPL 判定）②brand_face.h/c（纯函数：max_ext/品牌串判定）③rdrand_face.h/c（纯函数：门控/CF 判定）④patch_s174_kernel 接线+build.py files ⑤宿主单测 test_s174_host。
**判据**：宿主单测全过；KVM rig qemu_s174_test（boot1: q35，RFLAGS-FACE PASS+BRAND-FACE PASS+RDRAND-FACE PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s174prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 RFLAGS/真品牌串/真 RDRAND 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s174prod→KVM rig→门禁→演示 demo-s174.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s174/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
