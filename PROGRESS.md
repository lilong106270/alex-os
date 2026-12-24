# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-24）

**背景**：s141prod 基线（EFI 5421cf719cf7241d），fix29 定版，①确认实捕累计 14 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 -device help 实查）：isa-parallel/isa-applesmc/vmmouse 模型均在；ivshmem-doorbell 无 ivshmem-server、tpm-tis/crb 无 swtpm、virtio-fs 无 virtiofsd，本批不选；usb-braille 需 chardev brl 协议留候选。本批选 isa-parallel（LPT SPP 并口，新类）+isa-applesmc（Apple SMC 键值通道）+vmmouse（VMware backdoor 绝对指针）。
**假设（待证伪）**：①isa-parallel（iobase 0x378，data/status/control）：status 读非 0xFF（SELECT 位预期置位，数值照打印），data 写 0xA5 读回一致，control 写 0x0C 读回低位一致，逐字节 data+control 0x0C→0x0D→0x0C strobe 序列发 "ALEXS142" 至 chardev file（rig 核文件内容），[LPT] PASS；status==0xFF（-parallel none）静默。②isa-applesmc（iobase 0x300，data 0x300/cmd 0x304）：status 非 0xFF，READ_CMD 0x10 + key "#KEY" + len 4 读回键数 >0，READ_CMD + "OSK0" + len 32 首 4 字节 "ourh"（QEMU 默认 osk），status 轨迹照打印，[APPLESMC] PASS；status==0xFF 静默。③vmmouse（backdoor port 0x5658，magic 0x564D5868）：GETVERSION(cmd 10) 回 ebx==magic 且 eax 非 0 非全 1，ABSPOINTER_COMMAND(cmd 41, ebx=0x45414552) 启用后 STATUS(cmd 40) 可读、再以 0xF5 禁用，[VMMOUSE] PASS；ebx!=magic 静默。
**选单**：①lpt.h/c（纯函数：端口/位定义/strobe 序列/判定）②applesmc.h/c（纯函数：端口/命令/键判定）③vmmouse.h/c（纯函数：magic/命令/判定）④patch_s142_kernel 接线+build.py files ⑤宿主单测 test_s142_host。
**判据**：宿主单测全过；KVM rig qemu_s142_test（boot1: -parallel chardev file+isa-applesmc+vmmouse，LPT PASS+APPLESMC PASS+VMMOUSE PASS+SPLASH 且 lpt.out 含 ALEXS142；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且 -parallel none 下三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s142prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真并口/真 Apple SMC/真 VMware 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s142prod→KVM rig→门禁→演示 demo-s142.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s142/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 不可用时 ts 代理直连、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §171.1 裁决（2026-12-24 收官）
**达成**：宿主单测 12/12；KVM rig 11/11（boot1 三 PASS+LPT_FILE+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默）；s142prod EFI 94e26a74aab3138a（7,852,032B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s142/（rig-diag1/2/3 存档）。
- isa-parallel：status=D9（SELECT+ready）、ctl 读回 CC、data A5 往返，strobe 序列发 "ALEXS142" 至 chardev file 逐字一致（rig boot1+demo boot）。-parallel none 下静默。
- isa-applesmc：预登记假设②（#KEY 键数 >0）被证伪——QEMU 模型无 "#KEY" 键（length 后 status=00 未知键 vs OSK0/REV 的 05 数据就绪，数据口回陈旧字节，rig-diag2/3 定罪）；机制修正后以 OSK0 前缀 "ourh"（osk 属性显式注入，模型默认 osk 无效有警告）+REV=01130F00… 为据 PASS（rig boot1+demo boot）。无设备静默。
- vmmouse：GETVERSION version=6、ebx=magic，ABSPOINTER 启用后 status=1、再禁用（rig boot1+demo boot）。定罪：q35 默认自带 vmmouse，显式 -device vmmouse 因 i8042 link 未设拒启（rig-diag1 stderr）；boot2 以 -machine vmport=off 实现静默。
**门禁**：o153 run1 3/3、run2 1/3（**①命中**，h2=1089/h3=27DF 冻结而 h1/park 爬升）、run3 3/3、复跑 3/3；o215 首跑超时（boot4 ①，h1=9C1E 冻结余核爬升）、复跑 57/60 达判据；o177 17/17。双结果均记，判据未改。**①确认实捕累计 14->16 例**（本阶段 +2，均门禁长 boot 池）。
**演示**：demo-s142.mp4 302151B，三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第三十八步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §172 阶段一百四十三：P7 第三十八步 ctucan_pci、mioe3680_pci、usb-braille（督查发令自动衔接）
### §172.0 预登记（落盘后不事后改）
**背景**：s142prod 基线（EFI 94e26a74aab3138a），fix29 定版，①确认实捕累计 16 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 实查）：ctucan_pci（1760:ff00，BAR0 MEM 32K 桥/BAR1 MEM 64K 双核）/mioe3680_pci（13fe:c302，IO BAR0/BAR1 各 1K）/usb-braille（socket chardev 可启动，HID 类）模型均在；xen-platform 需 Xen guest（KVM 拒启 "requires a Xen guest"）本批不选。本批选 ctucan_pci（CTU CAN FD 开源核，新类）+mioe3680_pci（Advantech 双路 SJA1000 CAN 卡）+usb-braille（USB HID 盲文显示器）。
**假设（待证伪）**：①ctucan_pci（1760:ff00）：BAR0+0 桥 ID 高字节 0xC0、低字节核数 2；BAR1 核0 DEVICE_ID 寄存器（偏移 0）低 16 位 ==0xCAFD、高 16 位版本非零非全 1，MODE/STATUS 可读（数值照打印），[CTUCAN] PASS；无设备静默。②mioe3680_pci（13fe:c302）：IO BAR 内定位 SJA1000 窗（MOD 复位位+CDR PeliCAN+ACR/AMR 往返为据，BAR/步距以转储定罪打印），[MIOE3680] PASS；无设备静默。③usb-braille：HID 接口报告描述符含 Braille Display usage page 0x41（05 41），认领后配置中断 IN 端点并经中断 OUT/SET_REPORT 发盲文单元报告，rig 核 chardev socket 收到数据，[BRAILLE] PASS；无设备静默（boot2 无 braille 不打印）。
**选单**：①ctucan.h/c（纯函数：id/桥 ID/DEVICE_ID 判定）②mioe3680.h/c（纯函数：id/SJA1000 窗判定，复用 kvaser 寄存器定义口径）③usb_braille.h/c（纯函数：config 扫描/report 描述符 usage page 判定/单元报告构建）+xhci_hid3 claim 链接入（通用 tablet 前）④patch_s143_kernel 接线+build.py files ⑤宿主单测 test_s143_host。
**判据**：宿主单测全过；KVM rig qemu_s143_test（boot1: ctucan_pci 双 can-bus+mioe3680_pci 双 can-bus+qemu-xhci+usb-braille socket chardev，CTUCAN PASS+MIOE3680 PASS+BRAILLE PASS+SPLASH 且 braille chardev 收到数据；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s143prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 CTU CAN/真 Advantech 卡/真盲文显示器未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s143prod→KVM rig→门禁→演示 demo-s143.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s143/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 不可用时 ts 代理直连、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §172.1 裁决（2026-12-24 收官）
**达成**：宿主单测 13/13；KVM rig 11/11（boot1 三 PASS+BRAILLE_CHARDEV+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默）；s143prod EFI 4c86c2ed4f7a9871（7,859,200B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s143/（rig-diag1/2/3 存档）。
- ctucan_pci（1760:ff00）：bridge=C0000002 cores=2、id0/id1=0202CAFD（版本 2.2）PASS（rig boot1+demo boot）。定罪：第二核窗口不在 BAR1+0x8000（读 0，rig-diag1），扫描定位 +0x4000，驱动改为扫描定位不假设步距。xen-platform 需 Xen guest 本批未选（如实记）。
- mioe3680_pci（13fe:c302）：BAR0 off=0 stride=1、MOD 复位、CDR=FF（PeliCAN）PASS（rig boot1+demo boot，首跑即通）。
- usb-braille：预登记假设③（HID 类+usage page 0x41）被证伪——QEMU 模型 VID:PID=0403:FE72、接口 class FF、端点 bulk 型（rig-diag2/3 config 转储定罪）；机制修正后以 VID/PID 或 usage page 双身份认领、bulk/interrupt 端点均可，发送 "ALEXS143" 盲文单元报告 41B，chardev socket 收到 41B 数据 PASS（rig boot1）。demo boot 中 xHCI FS 口被 hub/wacom/net/audio 占满、braille 未枚举（多轮腾口未成），demo 以 CTUCAN/MIOE3680 两 PASS 出镜，braille 以 rig 串口+chardev 证据为准，如实记。
**门禁**：o153 三跑各 3/3＋o215 56/60＋o177 17/17；①未现身，确认实捕累计仍 16 例，挂账不变。判据未改。
**演示**：demo-s143.mp4 291814B 真屏实录，同步 GitHub demos/。下一步选项：P7 第三十九步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §173 阶段一百四十四：P7 第三十九步 pcm3680_pci、intel-iommu VT-d、smbus-ipmi SSIF（督查发令自动衔接）
### §173.0 预登记（落盘后不事后改）
**背景**：s143prod 基线（EFI 4c86c2ed4f7a9871），fix29 定版，①确认实捕累计 16 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 实查）：pcm3680_pci（13fe:c002，BAR0/BAR1 IO 各 256B）/smbus-ipmi（须 ipmi-bmc-sim，address 属性 0）/intel-iommu（sysbus，q35 无 kernel-irqchip=split 可启）模型均在；xen-platform 需 Xen guest 本批不选（如实记）。本批选 pcm3680_pci（Advantech PCM-3680 双路 SJA1000 CAN，补 mioe3680 姊妹卡）+intel-iommu（VT-d DMA 重映射，DMAR 表+寄存器）+smbus-ipmi（IPMI SSIF over I801 SMBus，复用 s141 主机+s140 IPMI 语义）。
**假设（待证伪）**：①pcm3680_pci（13fe:c002）：IO BAR 内定位 SJA1000 窗（MOD 复位位+CDR PeliCAN+ACR/AMR 往返为据，BAR/off/stride 转储定罪打印），[PCM3680] PASS；无设备静默。②intel-iommu：XSDT 含 DMAR 表（校验和过），DRHD 条目（type0）register base 非零，MMIO VER（+0x00）非零非全 1、CAP（+0x08）非零，ECAP/GSTS 数值照打印，[VTD] PASS；无 DMAR 表静默。③smbus-ipmi SSIF：BMC 从地址假设 0x10（address 属性 0 为默认），I801 block write（proto 0x14，cmd 0x02，payload [0x18,0x01] Get Device ID）完成无 DEV_ERR，block read（cmd 0x03）回 [0x1C,0x01,cc=0,devid...]，[SSIF] PASS；无 BMC（DEV_ERR）静默（boot2 恒有 I801 主机、无 BMC 须静默）。
**选单**：①pcm3680.h/c（纯函数：id/窗判定，复用 kvaser SJA1000 定义）②vtd.h/c（纯函数：DMAR/DRHD 解析/VER 判定）③smbus.h/c 扩展 block 传输 API（host ensure+block write/read，s141 自检行为不变）+ipmi_ssif.h/c（纯函数：SSIF 帧构建/响应判定）④patch_s144_kernel 接线+build.py files ⑤宿主单测 test_s144_host。
**判据**：宿主单测全过；KVM rig qemu_s144_test（boot1: pcm3680_pci 双 can-bus+intel-iommu+ipmi-bmc-sim/smbus-ipmi，PCM3680 PASS+VTD PASS+SSIF PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s144prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 PCM-3680/真 VT-d/真 BMC 未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s144prod→KVM rig→门禁→演示 demo-s144.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s144/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 不可用时 ts 代理直连、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §173.1 裁决（2026-12-24 收官）
**达成**：宿主单测 10/10；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默）；s144prod EFI 25c83ca15681f058（7,863,296B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s144/（rig-diag1/2 存档）。
- pcm3680_pci（13fe:c002）：bar0 off=0 stride=1、MOD 复位、CDR=80（PeliCAN）PASS（rig boot1+demo boot，首跑即通）。
- intel-iommu VT-d：DMAR DRHD base=FED90000、ver=10、cap=00D2008C22260206、ecap=F42、gsts=0 PASS（rig boot1+demo boot，首跑即通；仅认领未启用翻译）。
- smbus-ipmi SSIF：预登记假设③（address 属性 0 默认 0x10）被证伪——默认下 0x10 DEV_ERR 静默（rig-diag1 定罪），显式 address=0x10 后 block write/read 通：sts=02:02、n=0x0E、resp=1C:01:00:20…（cc=0，devid=0x20）PASS（rig boot1+demo boot）。smbus 扩展 block API（E32B 缓冲模式），s141 echo 自检行为不变。demo 中 BMC 对象不能与 isa-ipmi-kcs 共享、双 bmc-sim 亦拒，demo 省 KCS（s140 证据为准）且 PCI 槽满省 mioe3680（s143 证据为准），三新 PASS 均在 demo boot 串口实证。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3＋o215 56/60＋o177 17/17；①未现身，确认实捕累计仍 16 例，挂账不变。判据未改。
**演示**：demo-s144.mp4 295056B 真屏实录，同步 GitHub demos/。下一步选项：P7 第四十步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §174 阶段一百四十五：P7 第四十步 amd-iommu、ufs、nvdimm NFIT（督查发令自动衔接）
### §174.0 预登记（落盘后不事后改）
**背景**：s144prod 基线（EFI 25c83ca15681f058），fix29 定版，①确认实捕累计 16 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 -device help 实查＋逐个试启）：amd-iommu/ufs/nvdimm 模型均在且可启动；swtpm/virtiofsd/ivshmem-server 宿主均无，tpm/virtio-fs/ivshmem-doorbell 本批不选；xen-platform 需 Xen guest 本批不选（如实记）。本批选 amd-iommu（AMD-Vi DMA 重映射，补 s144 intel VT-d 姊妹件）+ufs（UFSHCI 存储控制器，新类）+nvdimm（ACPI NFIT 持久内存表解析，新类）。
**假设（待证伪）**：①amd-iommu（PCI 1022:1419）：BAR0 MMIO 可读，EXT_FEAT（+0x28）非零非全 1，CONTROL（+0x18）/DEV_TBL_BASE（+0x00）数值照打印，[AMDIOMMU] PASS；无设备静默。仅认领未启用翻译（同 VT-d 口径）。②ufs（UFSHCI，class 01/09，预期 1b36:0013）：BAR0 MMIO，CAP（+0x00）非零，VER（+0x08）非零非全 1（预期 0x0210/0x0300 量级），HCE（+0x34）写 1 后 HCS（+0x30）照打印（UCRDY bit3 预期置位，不作 PASS 门），[UFS] PASS；无设备静默。③nvdimm：ACPI NFIT 表存在，结构步行（hdr 40 起，type/len u16）找到 type0 SPA 结构且 SPA size>0，base/size 照打印，[NVDIMM] PASS；无 NFIT 表静默。
**选单**：①amd_iommu.h/c（纯函数：id/寄存器偏移/EXT_FEAT 判定）②ufs.h/c（纯函数：class/id 匹配/VER 判定）③nvdimm.h/c（纯函数：NFIT 结构步行/SPA 提取）④patch_s145_kernel 接线+build.py files ⑤宿主单测 test_s145_host。
**判据**：宿主单测全过；KVM rig qemu_s145_test（boot1: amd-iommu+ufs+nvdimm（machine nvdimm=on+memory-backend-ram 64M），AMDIOMMU PASS+UFS PASS+NVDIMM PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s145prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 AMD IOMMU/真 UFS/真 NVDIMM 未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s145prod→KVM rig→门禁→演示 demo-s145.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s145/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 不可用时 ts 代理直连、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §174.1 裁决（2026-12-24 收官）
**达成**：宿主单测 12/12；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默；过程 9/10×3 逐跑定罪，失败串口 rig-diag2/3 存档）；s145prod EFI d19622ef7e210b25（7,866,880B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s145/。
- amd-iommu：预登记假设①（PCI 1022:1419+BAR0 MMIO）被证伪——QEMU 模型呈现 1022:0000 class 08/06 且无 BAR（rig-diag2/3 config 转储定罪：cap 链 0x60→0x5C→0x58→0x40，IOMMU cap id 0x0F）；机制修正后走 ACPI IVRS/IVHD 取 MMIO base=FED80000，extfeat=29D3 PASS（rig boot1+demo boot；仅认领未启用翻译）。MMIO 偏移 EXT_FEAT=0x30（初版 0x28 误，查规范修正）。
- ufs（1b36:0013）：cap=0107021F、ver=0310、HCE 置位后 hcs=08（UCRDY）PASS（rig boot1+demo boot，首跑即通）。
- nvdimm NFIT：nfitlen=E0、base=100000000、size=4000000 PASS（rig boot1+demo boot base=101000000）。定罪：SPA base/size 偏移初版 +40/+48 错位 8 字节（base 读到 size 值），修正 +32/+40。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3＋o215 59/60＋o177 17/17；①未现身，确认实捕累计仍 16 例，挂账不变。判据未改。
**演示**：demo-s145.mp4 260449B 真屏实录，三 PASS 均在 demo boot 串口实证（demo PCI 槽满省 ctucan/pcm3680、双 vIOMMU 冲突省 intel-iommu，均以既往 rig 证据为准如实记），同步 GitHub demos/。下一步选项：P7 第四十一步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §175 阶段一百四十六：P7 第四十一步 vmcoreinfo、rocker、pci-ipmi-kcs（督查发令自动衔接）
### §175.0 预登记（落盘后不事后改）
**背景**：s145prod 基线（EFI d19622ef7e210b25），fix29 定版，①确认实捕累计 16 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 -device help 实查＋逐个试启）：vmcoreinfo/rocker/ib700 模型均在且可启动，pci-ipmi-kcs 须 ipmi-bmc-sim（无 bmc 属性拒启、带 bmc 可启）；mptspi/sungem/smbus-eeprom/tmp105 本构建无此模型；xen-platform 需 Xen guest 本批不选（如实记），tpm 需 swtpm 宿主无。本批选 vmcoreinfo（fw_cfg etc/vmcoreinfo 崩溃转储注记通道，补 vmgenid/ramfb fw_cfg 家族）+rocker（OpenFlow 硬件交换机 PCI，网络新类）+pci-ipmi-kcs（PCI IPMI KCS，补 s140 ISA KCS/s144 SSIF 服务器管理面）。
**假设（待证伪）**：①vmcoreinfo：fw_cfg 目录含 etc/vmcoreinfo 且 size>=64，DMA 写注记图案（ELF note 头形）后 PIO 读回一致，[VMCOREINFO] PASS；无文件静默。②rocker（预期 1b36:0006，class 02）：BAR0 MMIO，TEST_REG（+0x00）写图案读回一致，PORT_PHYS_COUNT（+0x08）数值照打印且 <=64，[ROCKER] PASS；无设备静默（vendor 1b36 非 virtio 网卡的未知 id 只打 diag 行定罪）。③pci-ipmi-kcs（PCI class 0C/07 prog-if 1=KCS）：BAR0 IO 窗 data=+0/status-command=+1，Get Device ID 经 KCS 序列（复用 s140 语义）回 cc=0、devid 照打印，[IPMI-PCI-KCS] PASS；无设备静默。
**选单**：①vmcoreinfo.h/c（纯函数：文件名/注记头构建/回读判定）②rocker.h/c（纯函数：id/寄存器偏移/端口数判定）③ipmi_pci_kcs.h/c（纯函数：class 匹配/BAR 窗判定，复用 ipmi_kcs.h 语义）④patch_s146_kernel 接线+build.py files ⑤宿主单测 test_s146_host。
**判据**：宿主单测全过；KVM rig qemu_s146_test（boot1: vmcoreinfo+rocker+ipmi-bmc-sim/pci-ipmi-kcs，VMCOREINFO PASS+ROCKER PASS+IPMI-PCI-KCS PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s146prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 vmcoreinfo 主机/真 Rocker 交换机/真 BMC 未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s146prod→KVM rig→门禁→演示 demo-s146.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s146/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 不可用时 ts 代理直连、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §175.1 裁决（2026-12-24 收官）
**达成**：宿主单测 11/11；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默；过程 8/10→10/10，失败串口 rig-diag1 存档）；s146prod EFI e17699e122c71fbe（7,872,512B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s146/。
- vmcoreinfo：预登记假设①（etc/vmcoreinfo size>=64）被证伪——QEMU 模型文件 size=0x10（16B，init 首字 00000001，rig-diag1 定罪）；机制修正后按实际 size DMA 写注记头 16B、PIO 读回一致 PASS（rig boot1+demo boot）。
- rocker（1b36:0006）：预登记 BAR0 假设被证伪——BAR0 MMIO +0/+8 读回 DEADBABE（rig-diag1 定罪），寄存器窗在 BAR1：TEST_REG 写 A146C0DE 读回一致、ports=0（未配端口）PASS（rig boot1+demo boot）；驱动改为逐 MMIO BAR 转储+试写定位。
- pci-ipmi-kcs（1234:1112，class 0C/07 prog-if 1）：BAR0 IO 窗 data=+0/status=+1，Get Device ID rlen=0x0F、devid=0x20 PASS（rig boot1+demo boot，首跑即通）。
**门禁**：o153 三跑各 3/3＋o215 60/60＋o177 17/17；①未现身，确认实捕累计仍 16 例，挂账不变。判据未改。
**演示**：demo-s146.mp4 287786B 真屏实录，三 PASS 均在 demo boot 串口实证（demo PCI 槽满省 dc390/ufs、BMC 不能共享省 smbus-ipmi，均以既往 rig 证据为准如实记），同步 GitHub demos/。下一步选项：P7 第四十二步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §176 阶段一百四十七：P7 第四十二步 ib700、pci-ipmi-bt、pci-serial-2x（督查发令自动衔接）
### §176.0 预登记（落盘后不事后改）
**背景**：s146prod 基线（EFI e17699e122c71fbe），fix29 定版，①确认实捕累计 16 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 -device help 实查＋逐个试启）：ib700/pci-ipmi-bt（须 ipmi-bmc-sim）/pci-serial-2x/cxl-type3（pxb-cxl 拓扑）/i2c-echo 模型均在且可启动；xen-platform 需 Xen guest 本批不选（如实记），tpm 需 swtpm 宿主无。本批选 ib700（iBASE 700 ISA 看门狗，补 i6300esb）+pci-ipmi-bt（IPMI BT 块传输，补 KCS ISA/PCI+SSIF 服务器管理面）+pci-serial-2x（多口 16550，补 s134 单口 pciserial；驱动同时认 4x）。cxl-type3 留下一批候选。
**假设（待证伪）**：①ib700：ISA IO 窗基址预期 0x441，寄存器读值非全 FF 可辨识，写超时/控制后读回或 ping 行为可证，[IB700] PASS；无设备（读全 FF）静默。看门狗使能后须设长超时或测后关闭，不得在 rig 内复位客机。②pci-ipmi-bt（PCI class 0C/07 prog-if 2=BT）：BAR0 IO 窗 control/data 两寄存器（偏移序待定罪转储），BT 序列（清指针、写长度+Get Device ID、置 H2B_ATN、等 B2H_ATN、读回）回 cc=0、devid 照打印，[IPMI-BT] PASS；无设备静默。③pci-serial-2x（预期 1b36:0003，4x 为 0004）：每口一个 IO BAR，逐口 scratch+loopback 自检全过、ports 数照打印，[PCISERIAL2] PASS；无设备静默。
**选单**：①ib700.h/c（纯函数：基址/寄存器判定）②ipmi_bt.h/c（纯函数：class 匹配/BT 控制位/帧判定，复用 ipmi_kcs.h 语义）③pciserial2.h/c（纯函数：id/口数判定，复用 pciserial.h 寄存器定义）④patch_s147_kernel 接线+build.py files ⑤宿主单测 test_s147_host。
**判据**：宿主单测全过；KVM rig qemu_s147_test（boot1: ib700+ipmi-bmc-sim/pci-ipmi-bt+pci-serial-2x，IB700 PASS+IPMI-BT PASS+PCISERIAL2 PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s147prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 IB700/真 BMC/真多口串口卡未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s147prod→KVM rig→门禁→演示 demo-s147.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s147/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 不可用时 ts 代理直连、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §176.1 裁决（2026-12-24 收官）
**达成**：宿主单测 11/11；KVM rig 13/13（boot1 三驱动 PASS+SPLASH+ib700 过期复位实证，boot2 pcnet DHCP+SPLASH+三新驱动静默，boot3 ib700 武装后禁用 PASS+SPLASH；过程 7/10→11/13→11/13→13/13，失败串口 rig-diag1–6 存档）；s147prod EFI cb944b23d48b6224（7,877,632B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s147/。
- ib700：预登记假设①（读值可辨识）被证伪——只写设备（0x441-442 写=禁用、0x443-444 写=使能，data&0xF 映射秒数 {30,28,…,2,0}，读恒 FF，rig-diag1/2 定罪+公开模型文档）；机制修正后 fw_cfg 门控自检（无 opt/alex.s147 静默不武装；有则武装 2s 过期复位 rig 实证；另有 opt/alex.s147off 武装后禁用 PASS），防误武装复位生产客机。
- pci-ipmi-bt（1234:1112，class 0C/07 prog-if 2）：控制位 CLR_WR 0x01/CLR_RD 0x02/H2B_ATN 0x04/B2H_ATN 0x08/SMS_ATN 0x10，ctrl+0/data+1；帧序 [len][netfn][seq][cmd]（seq 在 netfn 后，seq 在前 cc=C2 rig-diag5/6 定罪），Get Device ID rlen=0x0F、cc=0、devid=0x20 PASS（rig boot1+demo boot）。
- pci-serial-2x（1b36:0003）：预登记每口一 BAR 假设被证伪——单 IO BAR0 双口 stride 8（rig-diag1 定罪）；ports=2 found=2 mask=3 PASS（rig boot1+demo boot）；驱动同时认 4x。
**门禁**：o153 run1 3/3、run2 1/3 命中①（h1 冻结、h3/park 攀升签名，o153-run2-first 存档）、run3 3/3，复跑 3/3 双结果均记；o215 60/60＋o177 17/17。①确认实捕累计 17 例（本阶段 +1），挂账不变。判据未改。
**演示**：demo-s147.mp4 295341B 真屏实录，IPMI-BT/PCISERIAL2 两 PASS 在 demo boot 串口实证，ib700 无 fw_cfg 门控文件静默、以 rig 过期复位+禁用证据为准如实记，同步 GitHub demos/。下一步选项：P7 第四十三步广度下一批（cxl-type3/i2c-echo 候选）／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §177 阶段一百四十八：P7 第四十三步 cxl-type3、isa-ipmi-bt、i2c-ddc（督查发令自动衔接）
### §177.0 预登记（落盘后不事后改）
**背景**：s147prod 基线（EFI cb944b23d48b6224），fix29 定版，①确认实捕累计 17 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 -device help 实查＋逐个试启）：cxl-type3（pxb-cxl+cxl-rp 拓扑）/i2c-echo/isa-ipmi-bt（ioport 默认 228=0xE4）/i2c-ddc 模型均在且可启动；tpm-tis 需 swtpm chardev 宿主无；xen-platform 需 Xen guest 本批不选（如实记）。i2c-echo 已是 s141 smbus 自检从设备、专驱动属重复，本批不选。本批选 cxl-type3（CXL Type-3 内存设备，新类）+isa-ipmi-bt（ISA IPMI BT，补 s147 PCI BT 服务器管理面）+i2c-ddc（DDC EDID ROM 经 I801 SMBus 读，补 s141 smbus 面）。
**假设（待证伪）**：①cxl-type3：pxb-cxl 拓扑下出现 CXL 联盟 vendor 1e98 或 class 05 内存控制器函数，BAR0/BAR2 MMIO 存在且首 dword 非全 FF，id/class/BAR/首 dword 照打印，[CXL] PASS；无候选静默。仅认领未启用 HDM 解码/内存映射。②isa-ipmi-bt：ISA IO 0xE4 ctrl+0/data+1（同 s147 BT 帧序 [len][netfn][seq][cmd]），Get Device ID 回 cc=0、devid 照打印，[IPMI-ISA-BT] PASS；ctrl 读全 FF（无设备）静默。③i2c-ddc：SMBus 从地址 0x51（避 0x50 SPD），send-byte 设偏移+receive-byte 顺序读 EDID 头 8 字节 = 00 FF FF FF FF FF FF 00，[I2C-DDC] PASS；首读 DEV_ERR（无设备）静默。smbus 扩展 send/recv byte API，s141 自检行为不变。
**选单**：①cxl.h/c（纯函数：vendor/class 匹配/BAR 判定）②ipmi_isa_bt.h/c（纯函数：基址/帧判定，复用 ipmi_bt.h 语义）③i2c_ddc.h/c（纯函数：EDID 头判定）+smbus byte API 扩展 ④patch_s148_kernel 接线+build.py files ⑤宿主单测 test_s148_host。
**判据**：宿主单测全过；KVM rig qemu_s148_test（boot1: cxl 拓扑+ipmi-bmc-sim/isa-ipmi-bt+i2c-ddc，CXL PASS+IPMI-ISA-BT PASS+I2C-DDC PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s148prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 CXL 设备/真 BMC/真显示器 DDC 未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s148prod→KVM rig→门禁→演示 demo-s148.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s148/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 不可用时 ts 代理直连、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §177.1 裁决（2026-12-24 收官）
**达成**：宿主单测 9/9；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默；过程 8/10→10/10，失败串口 rig-diag1/1b2 存档）；s148prod EFI 85de058b518232d3（7,881,216B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。三驱动均未实机验标注。证据 results/o152-fix29s148/。
- cxl-type3：预登记假设①（vendor 1e98/class 05）被证伪——pxb-cxl 不设 bus_nr 时 root port 落 bus0 未配置、type3 不可见（monitor info pci 定罪）；bus_nr=16+cxl-fmw 后 type3=8086:0D93 class 05/02（monitor 记 1282）、BAR0/BAR2 已分配，r0=0 r2=00010000:3 PASS（rig boot1+demo boot；仅认领未启用 HDM/内存映射）。
- isa-ipmi-bt（IO 0xE4）：ctrl+0/data+1 同 s147 BT 帧序，Get Device ID rlen=0x0F、cc=0、devid=0x20 PASS（rig boot1+demo boot，首跑即通）。
- i2c-ddc：预登记地址 0x51 被证伪——q35 SPD EEPROM 占 0x50-0x57 并 ACK 回零、boot2 不静默（rig-diag1b2 定罪）；改 0x37（DDC/CI 地址）后 EDID 头 00 FF×6 00 PASS、boot2 静默（rig boot1+demo boot）。smbus send/recv byte API 扩展，s141 自检不变。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 首跑超时（boot3 命中①：F64HB h1/h3/park 冻结、h2 攀升，o215-first 存档）复跑 60/60；o177 首跑 media disk 未找到 harness 崩、复跑1 ESP 写失败超时、复跑2 17/17；多结果均记。①确认实捕累计 18 例（本阶段 +1），挂账不变。判据未改。
**演示**：demo-s148.mp4 293348B 真屏实录（113.5 秒，帧核验桌面+netdev/hwinfo），三 PASS 均在 demo boot 串口实证（demo PCI 槽满省 pci-serial-2x、pci-ipmi-bt 改 isa-ipmi-bt 同 BMC，均以 rig 证据为准如实记），同步 GitHub demos/。下一步选项：P7 第四十四步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §178 阶段一百四十九：P7 第四十四步 ne2k_isa、ioh3420 PCIe root port、isa-debugcon（督查发令自动衔接）
### §178.0 预登记（落盘后不事后改）
**背景**：s148prod 基线（EFI 85de058b518232d3），fix29 定版，①确认实捕累计 18 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 -device help 全量实查）：ne2k_isa（iobase 默认 768=0x300、irq 9）/ioh3420（Intel PCIe root port）/pcie-root-port/isa-debugcon（iobase 默认 233=0xE9、readback 属性）模型均在；usb-serial 已于 s114/s117 以 FTDI/CDC-ACM 验过不重复选；xen-platform 需 Xen guest 本批不选（如实记），tpm 需 swtpm 宿主无。本批选 ne2k_isa（ISA NE2000 DP8390，补 s126 PCI 版，注册 netdev）+ioh3420（PCIe root port 认领，补桥类）+isa-debugcon（Bochs/QEMU 调试口 0xE9）。
**假设（待证伪）**：①ne2k_isa：iobase 0x300/0x320/0x340/0x360 逐个探，CR 写 0x21 读回一致为在位门，PROM word 模式读 MAC（字节双写）且 MAC 单播非全 0/FF，配置同 s126 后注册 netdev "NE2000-ISA"，[NE2K-ISA] PASS；无在位静默。boot1 唯一 NIC 时 DHCP 应通（late registration 首设备 primary+DHCP）。②ioh3420：PCI class 06/04 header type 1 函数，cap 链含 PCIe cap 0x10，secondary bus/link status 照打印，[PCIE-RP] PASS；无 06/04 静默。仅认领不做热插拔/电源管理。③isa-debugcon：读 0xE9 得 rig 注入 readback 值 0xA5 为在位门，写 "ALEXS149" 至 chardev 文件逐字一致，[DEBUGCON] PASS；读回非 0xA5（无设备浮 FF）静默。
**选单**：①ne2k_isa.h/c（纯函数：base 表/CR 在位判定/MAC 判定，复用 ne2k.h ring 助手）②pcie_rp.h/c（纯函数：class/header 匹配/cap 判定）③debugcon.h/c（纯函数：端口/readback 判定）④patch_s149_kernel 接线+build.py files ⑤宿主单测 test_s149_host。
**判据**：宿主单测全过；KVM rig qemu_s149_test（boot1: ne2k_isa user netdev+ioh3420+isa-debugcon chardev file/readback=0xA5，NE2K-ISA PASS+DHCP ip=10.0.2.15+PCIE-RP PASS+DEBUGCON PASS+chardev 文件含 ALEXS149+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s149prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 ISA NE2000/真 PCIe root port 热插拔/真机 E9 口未实机验标注。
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
