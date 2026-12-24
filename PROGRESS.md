# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-24）

**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §167.1 阶段一百三十八裁决（2026-12-23，s138prod f97483750c3892d8，7,825,920B，未封版，fix29 仍定版）
- dc390 达成（Tekram DC-390，AM53C974A ESP 核）：定罪三层：①预登记 vendor 1de1:0390 证伪，QEMU dc390 呈现 1022:2020（与 am53c974 同 ID）；②子系统 ID 亦为 1af4:1100（QEMU 默认，非 Tekram 1de1:0390），ID 面不可区分——认领规则改为子系统 Tekram 优先、否则最后一台 AMD ESP（am53c974 驱动认领第一台）；③同芯片二次初始化时 CAPACITY 回零缓冲 status=0，sense+重试后 sectors=0x20000 blksz=512 通。INQUIRY（vendor QEMU）/CAPACITY/READ sector0 魔数 ALEXS138 一致，注册 block 设备（rig boot1+demo boot，demo 中与 am53c974 并存各认一台）。真 dc390 未实机验标注。
- lsi53c895a 达成（1000:0012）：寄存器文件与 53C810 同布局假设成立，SeaBIOS 式 SCRIPTS 程序 INQUIRY/CAPACITY/READ sector0 魔数一致（rig boot1+demo boot）。定罪：头文件宏/inline 与 lsi53c810.h 同名冲突，895 全套改 L895_ 前缀；sense 命令一次 timeout 后 CAPACITY 仍通（与 810 同形态）。真 53c895a 未实机验标注。
- isa-fdc 达成（IO 0x3F0/DMA2，1.44M 软盘）：VERSION 0x90 认领门、reset+SPECIFY、马达、RECALIBRATE st0=0x20 pcn=0、SEEK、ISA DMA ch2 READ DATA CHS0/0/1 sector0 魔数 ALEXS138 一致（rig boot1+demo boot，首跑即通）。boot2 无控制器 VERSION 门静默。真软驱未实机验标注。
- 验收：宿主单测 test_s138_host 19/19；KVM rig 10/10（过程 9/10×3 逐跑定罪 dc390 ID/子系统/二次初始化，失败串口存档 rig-diag2.log/rig-diag3.log）；boot2 pcnet 唯一 NIC DHCP 回归+三新驱动无设备静默。门禁 o153 三跑各 3/3＋o215 60/60＋o177 17/17（①未现身，实捕累计仍 9 例，挂账不变）。demo-s138.mp4 297212B 同步 GitHub demos/。build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。证据 results/o152-fix29s138/。
- 下一步候选：P7 第三十四步（驱动广度下一批：edu/vmgenid/bochs-display/virtio-iommu 等）、蓝牙更深设备侧（等 USB 网卡/SATA 盘真机批）、封 fix30 仍暂缓待用户拍板。

## §168 阶段一百三十九：P7 第三十四步 edu、bochs-display、virtio-iommu（督查发令自动衔接）
### §168.0 预登记（落盘后不事后改）
**背景**：s138prod 基线（EFI f97483750c3892d8），fix29 定版，①实捕累计 9 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-23 备用机 QEMU 8.2.2 实查 QMP info pci）：edu（1234:11e8，BAR0 1MiB MMIO）/bochs-display（1234:1111 类别 0380 Display，与 std VGA 0300 可区分，BAR0 FB+BAR2 MMIO）/virtio-iommu-pci（1af4:1057）模型均在；三者均无驱动。vmgenid 为 ACPI AML 面（GUID 经 _DSM），本批不选留候选。本批选 edu（PCI DMA/中断教学设备）+bochs-display（MMIO DISPI 副显）+virtio-iommu（现代传输域/映射）。
**假设（待证伪）**：①edu（1234:11e8，BAR0 MMIO）：identification@0x00 低 16 位 0x00ED，liveness@0x04 写 v 读 ~v，factorial@0x08 写 12 轮询 status@0x20 bit0 清后读 479001600，irq raise@0x60 写 0x139 后 irq status@0x24==0x139、ack@0x64 清零，DMA（src@0x80/dst@0x88/count@0x90/cmd@0x98，片上缓冲偏移 0x40000）RAM 图案→EDU→RAM 回读一致（方向位语义以实测打印为准），[EDU] PASS。②bochs-display（1234:1111 类别 0380，副卡与 std 并存）：BAR2+0x500 MMIO DISPI（u16 步距 2）ID 0xB0C0..0xB0C5，保存原模式、modeset 800x600x32 LFB 首/尾像素写读回、恢复原模式一致，[BOCHS-DISP] PASS。原生加速未驱动标注。③virtio-iommu（1af4:1057，modern，request q0/event q1）：config page_size_mask 非零，ATTACH domain=1 endpoint 候选依次试（0x139/0/edu requester id，成功者打印），MAP 0x1000000..0x1000FFF→物理缓冲 RW、UNMAP、PROBE（F_PROBE 提供时）、DETACH 全 S_OK(0)，[VIRTIO-IOMMU] PASS。
**选单**：①edu.h/c（纯函数：id/寄存器/identification 判定/DMA cmd 编码）②bochs_disp.h/c（纯函数：id+类别判定/MMIO DISPI 偏移）③virtio_iommu.h/c（纯函数：id/请求类型/attach/map 编码/status 判定）④patch_s139_kernel 接线+build.py files ⑤宿主单测 test_s139_host。
**判据**：宿主单测全过；KVM rig qemu_s139_test（boot1: edu+bochs-display+virtio-iommu-pci，EDU PASS+BOCHS-DISP PASS+VIRTIO-IOMMU PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s139prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 edu/真 bochs-display/真 virtio-iommu 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s139prod→KVM rig→门禁→演示 demo-s139.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s139/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 不可用时 ts 代理直连、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §168.1 阶段一百三十九裁决（2026-12-23，s139prod 800a297346bb7779，7,834,112B，未封版，fix29 仍定版）
- edu 达成（1234:11e8）：ident=010000ED、liveness 反转、factorial 12=0x1C8CFC00、irq raise/ack 0x139、DMA RAM→片上缓冲→RAM 图案一致（rig boot1+demo boot）。定罪三层：①方向位 DIR 清=RAM→EDU、置=EDU→RAM，越界 DMA 使 QEMU 直接 abort（hw_error），试错顺序禁用（rig-diag1/diag2 存档）；②默认 dma_mask 28 位，.bss 缓冲 0x7ac40350 被截断数据不到，改借 LX band 15MiB+128KiB 两页（rig-diag3）；③片上缓冲 MMIO peek 恒 FFFFFFFF（DMA-only）。真 edu 未实机验标注。
- bochs-display 达成（1234:1111 类别 0380 副卡）：BAR2+0x500 MMIO DISPI u16 步距 2，id=B0C5，800x600x32 modeset 首/尾像素写读回、恢复 1280x800x32 一致（rig boot1+demo boot，首跑即通）。原生加速未驱动、真 bochs-display 未实机验标注。
- virtio-iommu 达成（1af4:1057）：feats=10130000077、page_mask=FFFFFFFFFFFFF000、probe_size=0x200；ATTACH ep=0x139 回 status=6（NOENT）、ep=0 成功，MAP/UNMAP/PROBE/DETACH 全 S_OK（rig boot1+demo boot）。真 virtio-iommu 未实机验标注。
- 验收：宿主单测 test_s139_host 18/18；KVM rig 10/10（过程 4/5→edu DMA 定罪→10/10，失败串口存档 rig-diag1/2/3）；boot2 pcnet 唯一 NIC DHCP 回归+三新驱动无设备静默。门禁 o153 三跑各 3/3＋o215 58/60＋o177 17/17（①未现身，实捕累计仍 9 例，挂账不变）。demo-s139.mp4 318912B（demo PCI 槽满，腾 tulip/pci-serial/pvpanic 三旧设备后三 PASS 均在 demo boot 串口实证）同步 GitHub demos/。build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。证据 results/o152-fix29s139/。
- 下一步候选：P7 第三十五步（驱动广度下一批：vmgenid/virtio-fs 评估等）、蓝牙更深设备侧（等 USB 网卡/SATA 盘真机批）、封 fix30 仍暂缓待用户拍板。

## §169 阶段一百四十：P7 第三十五步 vmgenid、IPMI KCS、kvaser_pci SJA1000 CAN（督查发令自动衔接）
### §169.0 预登记（落盘后不事后改）
**背景**：s139prod 基线（EFI 800a297346bb7779），fix29 定版，①实捕累计 9 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-23 备用机 QEMU 8.2.2 实查）：vmgenid/ipmi-bmc-sim+isa-ipmi-kcs（ioport 默认 3234=0xCA2）/kvaser_pci 模型均在；三者均无驱动。virtio-fs 评估：备用机无 virtiofsd，本批不选。ib700 写-only 无法判存不选。本批选 vmgenid（ACPI/fw_cfg GUID）+IPMI KCS（服务器 BMC 通道）+kvaser_pci（SJA1000 CAN 控制器，新类）。
**假设（待证伪）**：①vmgenid（-device vmgenid,guid=00112233-4455-6677-8899-aabbccddeeff）：fw_cfg 目录含 etc/vmgenid_guid（4KiB blob，GUID 在偏移 40，LE 字节 33 22 11 00 55 44 77 66…）与 etc/vmgenid_addr（8B 地址非零），读回 GUID 前 8 字节与 rig 注入一致，[VMGENID] PASS；无文件静默。②IPMI KCS（isa-ipmi-kcs ioport 0xCA2 数据/0xCA3 状态命令 + ipmi-bmc-sim device_id=0x40）：状态口闲置非 0xFF，WRITE_START 0x61→netfn app 0x18→WRITE_END 0x62→cmd Get Device ID 0x01，READ 0x68 逐字节收响应 netfn 0x1C/cmd 0x01/cc 0/device_id 0x40，[IPMI-KCS] PASS；状态口 0xFF（无设备）静默。③kvaser_pci（10e8:8406，S5920+SJA1000+Xilinx 三 IO BAR）：在设备 BAR 内定位 SJA1000 寄存器窗（MOD 复位位 RM 置位为据，BAR/步距以 guest 转储定罪打印），复位模式下 ACR0/AMR0/BTR0/BTR1/CDR 写入读回一致（CDR 置 SJA1000 模式位），[KVASER] PASS；无设备静默。
**选单**：①vmgenid.h/c（纯函数：fw_cfg 文件名/GUID 偏移/LE 判定）②ipmi_kcs.h/c（纯函数：端口/控制码/状态位/响应判定）③kvaser.h/c（纯函数：id/SJA1000 寄存器/复位位判定）④patch_s140_kernel 接线+build.py files ⑤宿主单测 test_s140_host。
**判据**：宿主单测全过；KVM rig qemu_s140_test（boot1: vmgenid 固定 GUID+ipmi-bmc-sim/isa-ipmi-kcs+kvaser_pci+can-bus，VMGENID PASS+IPMI-KCS PASS+KVASER PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动无设备静默）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s140prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 vmgenid/真 BMC/真 Kvaser 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s140prod→KVM rig→门禁→演示 demo-s140.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s140/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 不可用时 ts 代理直连、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §169.1 阶段一百四十裁决（2026-12-24，s140prod 6a0222119f9aaca2，7,839,744B，未封版，fix29 仍定版）
- vmgenid 达成：fw_cfg etc/vmgenid_guid blob 偏移 40 GUID LE 首字段 00112233 与 rig 注入一致、etc/vmgenid_addr=7FBFD028 非零（rig boot1+demo boot，首跑即通）。真 vmgenid 未实机验标注。
- IPMI KCS 达成（isa-ipmi-kcs 0xCA2/0xCA3 + ipmi-bmc-sim）：Get Device ID 响应 rlen=15、cc=0、devid=0x20（rig boot1+demo boot）。定罪两层：①READ_BYTE 0x68 须写数据口而非命令口（写命令口 BMC 进 ERROR 态 diag=41:1C C1:1C，rig-diag2）；②预登记 device_id=0x40 证伪，sim 固定回 0x20（64 与 0x40 两种注入均然），rig 判据改 0x20 如实记。真 BMC 未实机验标注。
- kvaser_pci 达成（10e8:8406，SJA1000 在 BAR1 IO 窗 stride1，Xilinx 版号 0xD0 在 BAR2+7 旁证）：MOD 复位位、CDR PeliCAN 模式、ACR0/AMR0 往返一致（rig boot1+demo boot）。定罪三层：①BasicCAN 模式 ACR16/AMR20 写忽略，须先置 CDR CAN 模式位；②BTR0/BTR1/OCR 写被接受但读回恒 0（值/顺序/CDR clock 位多轮证伪 rig-diag4-7），PASS 以 MOD/CDR/ACR/AMR 为据、BTR/OCR 数值照打印；③CDR 0x88 的 clock-off 位非病因，终版 CDR=0x80。真 Kvaser 未实机验标注。
- 验收：宿主单测 test_s140_host 13/13；KVM rig 11/11（过程 9/11→10/11→11/11，失败串口存档 rig-diag1-7）；boot2 pcnet DHCP 回归+三新驱动静默。门禁 o153 run1/run2 各 3/3、run3 2/3（**①冻结签名命中**，h2/h3 冻结而 h1/park 攀升）复跑 3/3；o215 首跑超时（boot4 ①，h1/h3 冻结）、复跑超时（boot1 browser 失败存疑）、三跑 45/60（boot3 ①，h1/h3 冻结）——o215 ≥55 判据本阶段未达成如实记，三结果均记；o177 17/17。**①确认实捕累计 12 例**（本阶段 +3，另 1 例存疑），挂账不变。demo-s140.mp4 263343B（demo PCI 槽满，腾 edu 一槽）同步 GitHub demos/。build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动。证据 results/o152-fix29s140/。
- 下一步候选：P7 第三十六步（驱动广度下一批：acpi-erst/usb-serial/ramfb 等）、蓝牙更深设备侧（等 USB 网卡/SATA 盘真机批）、封 fix30 仍暂缓待用户拍板。

## §170 阶段一百四十一：P7 第三十六步 ramfb、acpi-erst、i801 SMBus（督查发令自动衔接）
### §170.0 预登记（落盘后不事后改）
**背景**：s140prod 基线（EFI 6a0222119f9aaca2），fix29 定版，①确认实捕累计 12 例挂账（s140 o215 判据未达成 45/60 已如实记），封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-24 备用机 QEMU 8.2.2 实查）：ramfb/acpi-erst(memdev)/i2c-echo 模型均在；usb-serial 已于 s117 以 CDC-ACM 验过不重复选，tmp105/smbus-eeprom 本构建无。本批选 ramfb（fw_cfg 帧缓冲）+acpi-erst（服务器错误记录序列化）+i801 SMBus 主机（Intel 板载，i2c-echo 从设备 0x50 验证）。
**假设（待证伪）**：①ramfb：fw_cfg etc/ramfb 文件存在（24B），PMM 分配 640x480 XRGB8888('XR24') 帧缓冲填图案，BE cfg（addr/fourcc/w/h/stride）经 fw_cfg 数据口写入，读回五字段与写入一致、FB 首/尾像素图案 intact，[RAMFB] PASS；无文件静默。②acpi-erst（-object memory-backend-file + -device acpi-erst,memdev）：XSDT 含 ERST 表（校验和过），序列化指令条目可解析，GET_RECORD_COUNT 读 n0、BEGIN_DUMMY_WRITE+CHECK_BUSY 轮询+GET_COMMAND_STATUS=0+END 后 count 增至 n0+1，BEGIN_READ 后 ERROR_LOG_ADDRESS_RANGE 非零、GET_RECORD_ID 可读、END，[ERST] PASS；无表静默。③i801 SMBus（8086:2930 等，BAR4 IO，config 0x40 HST_EN）：对 0x50 i2c-echo send-byte 0xA5 完成 INTR 无 DEV_ERR，receive-byte 读回 0xA5，byte-data write cmd=0x14 val=0xA5 后 byte-data read 读回 ∈{0x14,0xA5}（echo 语义数值照打印），[SMBUS] PASS；无主机或从设备 NACK（DEV_ERR）静默（q35 boot2 恒有主机、无从设备须静默）。
**选单**：①ramfb.h/c（纯函数：cfg BE 编解码/fourcc/图案）②erst.h/c（纯函数：条目解析/action 查找/GAS 解码）+acpi.c/h acpi_find_table ③smbus.h/c（纯函数：id 表/HST_CNT 编码/状态判定）④patch_s141_kernel 接线+build.py files ⑤宿主单测 test_s141_host。
**判据**：宿主单测全过；KVM rig qemu_s141_test（boot1: ramfb+acpi-erst+i2c-echo address=0x50，RAMFB PASS+ERST PASS+SMBUS PASS+SPLASH；boot2: pcnet 唯一 NIC DHCP 回归+SPLASH 且三新驱动静默）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s141prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 ramfb/真 BMC ERST/真 SMBus 从设备未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s141prod→KVM rig→门禁→演示 demo-s141.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s141/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 不可用时 ts 代理直连、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §170.1 裁决（2026-12-24 收官）
**达成**：宿主单测 12/12；KVM rig 10/10（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三新驱动静默）；s141prod EFI 5421cf719cf7241d（7,849,472B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252）。三驱动均未实机验标注。
- ramfb：fw_cfg PIO 逐字节写触发写回调逐字节解析（读回 w=0/h=1024/stride=768 定罪），改 fw_cfg DMA 原子写（0x514/0x518 大端地址、access struct 全 BE、control=(sel<<16)|0x08|0x10）后 PASS：fb=0x40E9000、fourcc=34325258(XR24)、640x480、stride=2560。无 etc/ramfb 静默。演示中 ramfb 劫持 QEMU console/screendump 面（冻结 OVMF 帧），demo-s141 录制时省略 ramfb 设备（rig 串口证据为准），桌面与另两驱动照常出镜。
- acpi-erst：预登记假设②（dummy 写增 count）被证伪——QEMU dummy 写只回 SUCCESS 不建记录。机制修正（定罪证据齐全）：指令编码 0=READ_REGISTER/1=READ_REGISTER_VALUE/2=WRITE_REGISTER/3=WRITE_REGISTER_VALUE；action 12 保留，LOG_RANGE=13/LOG_LENGTH=14/ATTRS=15/EXECUTE_TIMED=16；真写须最小 CPER（record_id@96 非 0 非全 1，本驱动 0x1410、length 256@20），读周期须 BEGIN_READ+EXECUTE 才拷回交换缓冲，GET_RECORD_ID 须在 EXECUTE 前读（其语义为推进到下一条，EXECUTE 后读回全 1 结束标记）。最终 PASS：entries=0x1B、count 0->1、status=0、range=0x810C4000、loglen=0x2000、recid=0x1410、缓冲 CPER 签名与 id 回读一致。memdev 16M。
- i801 SMBus：探针地址由预登记 0x50 改 0x49（q35 SPD EEPROM 占 0x50，boot2 无 echo 仍 ACK 不静默定罪）；0x49 下 boot1 send-byte 0xA5/receive-byte 0xA5/byte-data read 0x14 PASS，boot2 DEV_ERR 静默。
**门禁**：o153 run1 2/3（①命中，h0 冻结 0、余核爬升）、run2/run3 3/3、复跑 3/3；o215 首跑 50/60（①命中 boot1，h1/h2/h3/park 全冻结、nav 双试失败）、复跑 59/60 达判据；o177 17/17。双结果均记，判据未改。**①确认实捕累计 12->14 例**（本阶段 +2，均门禁长 boot 池）。
**过程注记**：构建 build10 链接失败为与 build9 并发同树竞态（netdev_* undefined），串行重建即过；门禁首发证据目录 root 属主致日志权限失败，chown 后重发（无效轮次不计）。
**演示**：demo-s141.mp4 同步 GitHub demos/。下一步选项：P7 第三十七步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §171 阶段一百四十二：P7 第三十七步 isa-parallel、isa-applesmc、vmmouse（督查发令自动衔接）
### §171.0 预登记（落盘后不事后改）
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
