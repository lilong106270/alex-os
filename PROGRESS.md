# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-21）

**落地**：①USB 音频 UAC1 src/usb_audio.c/.h＋xHCI isoc 端点（xhci_hid3_add_isoc/isoc_xfer、Isoch TRB SIA）；②USB UAS src/usb_uas.c/.h（08/06/62 识别、pipe usage 描述符实证为 04 24 <id> 00 无 subtype、IU 编解码、status 先挂）；③igc src/igc.c/.h＋ixgbe src/ixgbe.c/.h 现编注册 netdev（未实机验标注）；④tg3 src/tg3.c/.h 识别＋描述符单测、claim 延期（固件 PHY bring-up 不可验）；⑤gpuinfo shell（PCI 显示枚举＋GOP 固定模式评估，native modeset 未做如实记）；⑥CDC-NCM 认领路径（NTB16 收发＋GET_NTB_PARAMETERS/SET_NTB_INPUT_SIZE，未实机验标注，ECM 回归 PASS）。附带修复 xhci_cmd_enable_slot last_slot 未清（多设备全扮 slot1）、FS/LS EP0 mps 8、stream doorbell/TRB stream id 基础设施（add_bulk_stream）。
**验收**：宿主单测 test_s110_host 24/24。KVM rig qemu_s110_test **5/8 FAIL 如实记**：SPLASH/DHCP/CDC-ECM/GPUINFO/NETDEV 过；USB_AUDIO/USB_UAS/USBAUDIO_TONE 未过——usb-audio FS 设备描述符 stall cc=6（枚举层，未定罪）；usb-uas 数据管道 stall cc=6（需 primary streams，stream 尝试挂死已回退 plain bulk，BOT usb-storage 对照 PASS sectors=0x20000）。判据不事后改，音频/UAS guest 认领未达成、代码与单测在树。
**门禁**：s110prod EFI cc2aa178110db5fa（7,624,704 B，markers 0x740be0/0x740c60 重推导）o153 三跑各 3/3、o215 56/60、o177 17/17，①签名零命中。未封版，定版仍 P11-fix29，①维持挂账。build EFI 还原 fix27，QEMU 无残留。
**演示**：demo-s110.mp4 真屏实录（开机动画→桌面→netdev/gpuinfo/usbaudio shell），同步 GitHub demos/。串口存档 results/o152-fix29s110/。
**下一步**：P7 第七步候选——xHCI streams 定版（UAS 认领）/USB 音频枚举 stall 定罪/WPA3（等 AP）/封 fix30（①监测）/真机双系统（等加 SATA 盘）。

## §140 阶段一百一十一：备用机 PCI 直通（VFIO）驱动开发 rig（2026-12-21 用户经贾维斯拍板）
### §140.0 预登记（落盘后不事后改）
**背景**：s110prod 形态基线（EFI cc2aa178110db5fa），fix29 定版，①挂账。备用机 IOMMU 分组实测（2026-12-21 本步复核）：xHCI 00:14.0＋伴随 00:14.2 组3、CNVi WiFi 00:14.3 组4、SATA AHCI 00:17.0 组6、RTL8111 01:00.0 组10、NVMe 02:00.0 组11（宿主盘勿动）；UHD630/声卡组9 不可直通。宿主现状：lsblk 仅 NVMe（AHCI 下无盘）、lsusb 仅蓝牙 8087:0aaa（CNVi BT，无关键 USB 依赖）、geph5 active。
**选单**：①可复现直通 rig 脚本 vfio_rig.sh（status/bind/unbind/restore，安全检查：SATA 下有宿主盘拒绝绑定、USB 有非蓝牙设备拒绝绑定、网卡/WiFi/NVMe 默认拒绝仅备脚本不执行）＋文档 VFIO-RIG.md（绑定/解绑/恢复宿主全流程）；②KVM+OVMF 直通验收 qemu_s111_test：vfio-pci 直通 AHCI（00:17.0）＋xHCI（00:14.0/00:14.2），s110prod EFI 不改内核；③r8169/Wi-Fi 直通脚本备好不执行（等用户 USB 网卡到货，宿主管理口不断）。
**判据**：直通 boot 串口——[SPLASH] done、DHCP、[AHCI INIT] PCI class match（宿主无 SATA 盘，预期 no disks found，真盘读写待用户加 2.5 寸盘后补验、如实标注不冒充）、[XHCI] ports= 非零、[XHCI] device vid=8087 pid=aaa（真蓝牙设备枚举）、桌面 shell netdev 行；直通结束后解绑恢复：lspci 驱动 ahci/xhci_hcd 恢复、lsusb 蓝牙回来、geph5/宿主服务健康；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s110prod 同 EFI，①签名监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序（耗时升序）**：rig 脚本＋文档→绑定冒烟（lspci vfio-pci 核验）→直通验收 boot→解绑恢复核验→演示 demo-s111.mp4（直通 boot 真屏实录）同步 GitHub demos/→门禁。串口存档 results/o152-fix29s111/（备用机），独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，不动用户游戏进程与宿主服务（Geph/geph5 绝不停、ERP、黑色帝国、大肥鱼、看板采集），KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；绑定前确认宿主无服务依赖；直通结果是驱动证据不替代封版门禁；trap 保证异常也解绑恢复；绝不用 pkill -f/pgrep -f，杀 QEMU 按 PID。
### §140.1 裁决（2026-12-21）
**落地**：rig 脚本 vfio_rig.sh（status/bind/unbind/restore＋安全检查：SATA 有宿主盘拒绝、USB 有非蓝牙设备拒绝、网卡/WiFi 仅 --with-net 且本步未执行）＋VFIO-RIG.md＋qemu_s111_test.py＋run_s111.sh（trap 自动恢复）＋run_demo_s111.sh，存备用机 o152-hunt/。
**直通证据驱动修复三处**（QEMU 模型全掩盖、真 PCH xHCI 暴露）：①xhci_hw_run 端口上电 PORTSC.PP＋连接等待（原 CCS 永不置位、零设备）；②Slot Context Context Entries=1（原 0 被 Intel 拒绝 Address Device）；③FS EP0 初始 MPS 64＋读描述符后 Evaluate Context 按 bMaxPacketSize0 修正（原 FS=8 使蓝牙 cc=3 Babble；usb-audio 的 8 由修正路径兼容）。构建 s111prod EFI fad3ef08e72a0346（7,627,776 B，markers 0x7413e0/0x741460）。
**验收**：qemu_s111_test **8/8 PASS**（SPLASH/DHCP/真 AHCI PCI class match＋no disks found 如实/真 xHCI ports=0x18/真蓝牙 vid=00008087 pid=00000AAA class=E0 枚举/port 0xE FS/NETDEV）。过程：s110prod 首跑 7/8（蓝牙未枚举）→三处修复逐跑定罪（7/8×3，串口存档 serial-accept-s110prod/run4）→8/8。AHCI 真盘读写未验（宿主无 SATA 盘，待用户加 2.5 寸盘补验）；bt_attach interrupt setup FAIL 如实记（枚举达成、蓝牙功能未达成）。每次直通后 restore 核验：ahci/xhci_hcd 驱动恢复、蓝牙回宿主、geph5 active、QEMU 无残留。
**门禁**：s111prod o153 三跑各 3/3、o215 55/60、o177 17/17，①签名零命中。未封版，定版仍 P11-fix29，①维持挂账。build EFI 还原 fix27。
**演示**：demo-s111.mp4 直通 boot 真屏实录 39.5 秒（开机动画→桌面→netdev/gpuinfo/usbaudio shell，串口含真蓝牙枚举行），同步 GitHub demos/。串口存档 results/o152-fix29s111/（备用机）。
**下一步**：USB 网卡到货→bind --with-net 验 r8169 真卡＋WiFi 9560；2.5 寸 SATA 盘→AHCI 真盘读写补验＋双系统；或 P7 第七步（xHCI streams/UAS、USB 音频 stall 定罪）/封 fix30（①监测）。

## §141 阶段一百一十二：P7 第七步 xHCI streams 定版攻 UAS＋USB 音频枚举 stall 定罪（督查发令自动衔接）
### §141.0 预登记（落盘后不事后改）
**背景**：s111prod 基线（EFI fad3ef08e72a0346），fix29 定版，①挂账。s110 未达成：usb-uas 数据管道 stall cc=6（plain bulk，stream 尝试挂死回退）；usb-audio FS 设备描述符 stall cc=6（slot2 首读即 stall，枚举层未定罪）。BOT usb-storage 与 CDC-ECM 对照 PASS 不得退化。
**假设（待证伪）**：①音频 stall——EP0 传输环全局单例跨 slot 复用：slot2 EP0 上下文 dequeue 指向环基址，而软件 enqueue 已推进，HC 重放 slot1 旧 TRB 致 stall；修复＝per-slot EP0 环。②UAS——status/data 管道须 primary streams（command 管道无 stream），tag＝stream id；stream 上下文/MaxPStreams/LSA/doorbell 逐项对 spec 核。
**判据**：宿主单测 test_s112_host（stream 上下文编码、SCA 布局、doorbell/TRB stream id、EP0 环 slot 隔离逻辑）全过；KVM rig qemu_s112_test（usb-audio 枚举认领 PASS＋tone isoc 完成>0、usb-uas 认领 PASS sectors、usb-storage BOT 回归、CDC-ECM 回归、DHCP、SPLASH）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s112prod，①签名监测并入、命中如实记不改判据）。认领未达成如实记不冒充，FAIL 不事后改口径。
**顺序**：复现两 stall（s111prod rig）→定罪→EP0 per-slot 环→UAS streams 接线→宿主单测→构建 s112prod→KVM 验收→门禁→演示 demo-s112.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s112/（备用机），独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。

### 141.1 裁决（2026-12-21 晚，阶段一百一十二收官）

- **UAS 认领达成**。定罪链：①status/data 管道 plain bulk 在 UAS 设备上 stall cc=6（s110 遗留）→ 必须 primary streams；②stream 尝试初挂：SCA entry 只写 DCS（ring|1），SCT 位段（bits 3:1）为 0＝secondary TR 语义，HC 不服务 stream TRB（无 completion）；改 ring|3（DCS=1＋SCT=1 primary TR）后 INQUIRY/TUR/READ CAPACITY 全通，`[USB UAS] PASS sectors=0x20000`。配套：MaxPStreams=1（2 entries）、SCA 64 项全填同 ring、uas_cmd 先 arm status+data 再发 command IU、tag=stream id=1、Configure 时 Slot Entries 覆盖最高 DCI。
- **USB 音频认领达成**。定罪三层：①`usb_parse_config` 强制 IN endpoint，usb-audio 只有 isoc OUT → 整配置被拒（多设备时表现为枚举 stall 假象的下游）；IN 改可选、HID 调用方自带门控。②EP0 传输环全局单例跨 slot 复用：slot N 的 EP0 context dequeue 指环基址而软件 enqueue 已推进，HC 重放旧 TRB → 改 per-slot EP0 rings（8 槽，Address/control 前切换保存/恢复）。③UAC1 描述符 subtype 记反：AS_GENERAL=1（非 2）、FORMAT_TYPE=2（非 3），scan 恒 ch/sub/rate=0 拒认领。修后 `UAC1 stream=1 alt=1 ep=1/0xC0 ch=2 bits=16 rate=48000 PASS`；采样率 SET_CUR 被 QEMU 拒（continuing，如实记）。④isoc tone 342 包超旧 200 包 cap 恒 0 completion → isoc_xfer 分批 100 包/批，tone completions=0x15A=342。
- 验收（KVM，s112prod EFI `648f631350c45d56`，7,629,824 B）：宿主单测 12/12；rig 两 boot（BOT 与 usb-net 同 boot 时 net 不出现，分 boot 如实记）**10/10**：SPLASH/DHCP/USB_AUDIO/USB_UAS/CDC_ECM/TONE/GPUINFO/NETDEV＋BOT_SPLASH/BOT_MSC。BOT 与 CDC-ECM 对照未退化。
- 门禁：o153 三跑各 3/3、o215 **60/60**（①签名 wedge=1 四 boot 全 0，未捕获）、o177 首跑 media disk 未找到 harness 崩（P0 前段全 True）、复跑 **17/17**。build EFI 已还原 fix27。
- 演示 `demo-s112.mp4` 52 秒 254,964 B（真屏：splash→解锁→netdev/gpuinfo/usbaudio），同步 GitHub demos/。
- 残留/如实：UAS 只验单 outstanding tag=1 读写路径（INQUIRY/TUR/READ CAPACITY），多 tag 并发/WRITE 未验；音频 SET_CUR 采样率被拒、只验 isoc OUT completion 未验听感；usb-audio/UAS 均 QEMU 模型，未实机验。fix29 仍定版，s112 未封版；①挂账不变。
- 下一步候选：P7 第八步（蓝牙 HCI 功能/UAS WRITE+多 tag/CDC-NCM 实证）、封 fix30 再试门禁、等备用机加盘真机双系统、等 USB 网卡到货 VFIO 验 r8169。

## §142 阶段一百一十三：P7 第八步蓝牙 HCI＋UAS WRITE/多 tag＋CDC-NCM 实证（督查发令自动衔接）
### §142.0 预登记（落盘后不事后改）
**背景**：s112prod 基线（EFI 648f631350c45d56），fix29 定版，①挂账。s111 真 xHCI 直通枚举真蓝牙 8087:0AAA 但 bt_attach interrupt setup FAIL（无 cc 记录）；s112 UAS 只验单 tag 读路径；CDC-NCM 认领路径落地未实证（QEMU 8.2 usb-net 无 NCM 配置、宿主无 dummy_hcd，guest 实证上限如实记）。BOT/CDC-ECM 对照不退化。
**假设（待证伪）**：①蓝牙 interrupt Configure Endpoint 被真 Intel xHCI 拒：周期端点上下文 Max ESIT Payload=0（DW4 高 16 位未填，QEMU 容忍）；修复＝周期端点 ESIT=mps（isoc 含 burst 口径）＋add_interrupt 失败打 cc 定罪留证。②UAS 多 tag 须每 tag 独立 stream ring＋SCA 分项＋事件按 TRB 指针分派（同 DCI 多 ep 结构首匹配必串话）。③NCM RX 只交付首 datagram，多 datagram NTB 丢包。
**判据**：宿主单测 test_s113_host（ESIT 编码、SCA/MaxPStreams 编码、UAS IU 多 tag、NCM 多 datagram build/parse、HCI 事件解析）全过；KVM rig qemu_s113_test（usb-uas WRITE 回读恢复 PASS＋MULTITAG n=4 PASS、usb-storage BOT 回归、CDC-ECM 回归、DHCP、SPLASH）全过；VFIO 直通真蓝牙（绑定前确认宿主无依赖、trap 恢复并验证 ahci/xhci_hcd＋蓝牙回宿主＋geph5 active）：[BT] dongle ok addr 非零＋hci 版本行达成 HCI 功能，未达成带 cc 如实记不冒充；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s113prod，①签名监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：ESIT/cc 仪器→UAS 多 stream/tag→NCM 多 datagram→宿主单测→构建 s113prod→KVM rig→VFIO 蓝牙→门禁→演示 demo-s113.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s113/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证。

### §142.1 阶段一百一十三裁决（2026-12-21，s113prod eab0e82d14f2f30f，7,637,504B，未封版，fix29 仍定版）

- UAS：WRITE 回读恢复 PASS＋MULTITAG n=4 PASS（4 stream 独立 ring，SCA SCT=1 primary TR）；BOT/CDC-ECM 对照 PASS 不退化。
- CDC-NCM：多 datagram NTB16 build/parse＋RX 全交付落地，宿主单测 34/34；QEMU 8.2.2 usb-net 无 NCM 配置、宿主无 dummy_hcd，guest NCM claim 未实证，如实标注不冒充。
- 蓝牙 HCI：未达成（预登记口径 FAIL）。真 8087:0AAA VFIO 直通 15 轮，每轮 RESTORE-OK、蓝牙回宿主、geph5 active。ESIT 修复后 interrupt setup 通、枚举/ACL bulk 配置通、HCI command control 传输 cc=1，但 interrupt 事件 TRB dequeue 恒不动（ep Running、MFINDEX 推进、PORTSC U0/FS、slot Configured），Intel 0xFC05/标准 Read Version/HCI Reset 均无事件。已证伪：bt_poll 收割、bmRequestType、TRB 长度、SET_INTERFACE、等待时长、scratchpad（已实现保留）、ACL 先配、Clear Halt、静态 DMA 缓冲、control data chain（保留，setup chain 有害已撤）、ISP+4 TRB、remote wakeup+SCO alt0。宿主侧 bluetoothd 缺失、hci0 拉起 ENODEV，usbmon 对照未取得。下一步候选：固件下载路径（.sfi vendor 命令）、usbmon 真对照、真实 HID interrupt 对照。
- 附带真硬件修复保留：xHCI scratchpad buffers（DCBAA[0]）、DMA arena 256K→1MiB、control data-stage chain 位、周期端点 ESIT。
- rig 12/12 PASS；门禁 o153 三跑 3/3＋o215 59/60（halt 签名 0）＋o177 17/17，①未现身。demo-s113.mp4 52.5s 已同步 GitHub demos/。

## §143 阶段一百一十四：P7 第九步蓝牙固件下载路径续猎＋驱动广度下一批（督查发令自动衔接）
### §143.0 预登记（落盘后不事后改）
**背景**：s113prod 基线（EFI eab0e82d14f2f30f），fix29 定版，①挂账，封 fix30 暂缓。蓝牙 8087:0AAA 真机直通枚举/命令 ACK 通、事件 TRB 不动，12 变量证伪（§142.1）。宿主侧新证据（本步开工复核）：dmesg 示固件 ibt-17-16-1.sfi 已加载、Firmware Version 155-35.23、每次 restore 后 "Firmware already loaded"；设备 FS 12Mbps，EP1 IN interrupt mps64 iv1。固件文件在宿主 /lib/firmware/intel/（linux-firmware 分发，.zst 压缩）；Alex 侧使用须经 /firmware/ 用户自备通道，不把专有固件打进产品镜像、不冒充。
**假设（待证伪）**：①宿主 btusb 初始化序列与我方有关键差异（usbmon 对照定罪：reset 后首命令/SET_INTERFACE/端点开启顺序/控制传输字段）；②设备经客机 xHCI reset 后回 bootloader、须走 Intel 固件下载序列（0xFC05 版本→.sfi 分片 0xFC0E/厂商命令→boot params→Intel reset→DDC）才发事件；③我方 interrupt 端点上下文/周期调度与真 PCH 仍有差异（对照宿主 xhci 上下文或真实 HID interrupt 对照）。
**选单**：①蓝牙：usbmon 宿主对照（usbreset 重探、抓首命令序列）→据证据修 bt_attach（Intel 版本读/固件下载路径骨架：.sfi 解析＋分片发送＋boot params＋Intel reset，固件经 /firmware/ibt-17-16-1.sfi 自备通道、缺失响亮标注）→VFIO 直通验证（每轮 trap 恢复、核 geph5 active＋蓝牙回宿主）；②广度：USB CDC-ACM 串口驱动（QEMU usb-serial 实证 echo 回环）＋CH340/CH341 识别与初始化序列（无 QEMU 模型、宿主单测、未实机验标注）；③宿主单测 test_s114_host（Intel 版本 TLV/旧格式解析、.sfi 头校验、CDC-ACM line coding、CH340 寄存器序列编码）。
**判据**：宿主单测全过；KVM rig qemu_s114_test（CDC-ACM 认领 PASS＋echo 回环、CDC-ECM/BOT 回归、DHCP、SPLASH）全过；VFIO 蓝牙：[BT] dongle ok addr 非零＋hci 版本行达成，未达成带新证据如实记不冒充；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s114prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：usbmon 对照→bt 修订→CDC-ACM/CH340→宿主单测→构建 s114prod→KVM rig→VFIO 蓝牙→门禁→演示 demo-s114.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s114/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务（geph5 绝不停），KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证；固件不进产品镜像。
### §143.1 阶段一百一十四裁决（2026-12-22，s114prod 6fa689e4017a071c，7,645,696B，未封版，fix29 仍定版）

- 蓝牙 HCI：未达成（预登记口径 FAIL），新证据三条。①宿主 usbmon 对照取得：btusb 首命令 0xFC05 参数 0xFF（TLV，事件 104B，img_type=3 operational、vid/pid 记录在案），次 0xFC05 无参，随后 0x1009/0xFC52/0xFCA6/HCI Reset 全通；固件 ibt-17-16-1.sfi 已加载 155-35.23，每次 restore 后 "Firmware already loaded"。②我方改 TLV 首命令＋cmd_params 128＋TRB 256 后事件仍不动（intel-tlv wait=0）；去掉 SET_INTERFACE/clear-halt 后 HCI 控制传输本身 cc=0 超时不完成，恢复 SET_INTERFACE＋clear-halt 后控制完成、事件不动——SET_INTERFACE 是控制完成的必要条件（新定罪点）。③固件下载路径骨架落地：TLV 解析（img_type 1=bootloader/3=operational）、bootloader 时经 /firmware/ibt-17-16-1.sfi 自备通道加载＋.sfi 合理性校验，缺失响亮标注；分片发送序列未实现（无 bootloader 实捕不冒充，固件不进产品镜像）。VFIO 两轮均 RESTORE-OK、蓝牙回宿主、geph5 active。
- 广度：FTDI 串口认领达成（QEMU usb-serial 实为 FT232 0403:6001，证据驱动 pivot；CDC-ACM 描述符扫描/line coding 落地待真 ACM 设备，CH340 识别＋波特率因子落地、未认领未实机验标注）。FTDI vendor 控制＋bulk TX/RX 回声 PASS（PING→PONG，状态头剥离）。
- 附带真修复：xHCI EP0 stall 恢复（Reset Endpoint＋Set TR Dequeue＋重试一次）——探针 stall（cc=6）后 EP0 永久死亡、后续控制全超时，FTDI 认领因此假失败；恢复后 rig 全通。此修复对蓝牙槽同样生效但事件仍不动，蓝牙根因另有其人。
- 验收：宿主单测 test_s114_host 26/26；KVM rig 8/8（SPLASH/DHCP/FTDI claim/TX/echo/ECM 回归/BOT 回归）；门禁 o153 三跑各 3/3＋o215 60/60＋o177 17/17，①未现身。demo-s114.mp4 52s 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。
- 下一步候选：蓝牙真实 HID interrupt 对照（验周期端点本身）/CNVi 伴随 WiFi 固件路径、P7 第十步（RNDIS/NVMe 多队列/HDMI 音频）、封 fix30 再试门禁、等备用机加盘真机双系统。

## §144 阶段一百一十五：蓝牙真实 HID interrupt 对照＋P7 第十步驱动广度（督查发令自动衔接）
### §144.0 预登记（落盘后不事后改）
**背景**：s114prod 基线（EFI 6fa689e4017a071c），fix29 定版，①挂账，封 fix30 暂缓。蓝牙 8087:0AAA 事件 TRB 不动，SET_INTERFACE 为控制完成必要条件，固件 operational（§143.1）。宿主 lsusb 复核：真 USB 设备仅蓝牙一只，无真实 HID 可直通对照——HID 对照以 QEMU usb-kbd/usb-mouse 周期中断收割为等效对照并如实标注模型级，真机对照缺口不冒充。
**假设（待证伪）**：①周期端点收割通路本身无病（HID 对照 PASS）而蓝牙事件不动，则病在设备侧/端点配置细节；未试变量：re-doorbell、Stop Endpoint＋Set TR Dequeue＋rearm、drop+add 重配 interrupt EP（iv 编码覆盖/CErr=0）。②NVMe 单 IO 队列是吞吐/并发上限，Set Number of Queues＋第二 IO 队列对 QEMU nvme 模型可实证。
**选单**：①蓝牙：bt_attach 失败路径依次试 re-doorbell→Stop/SetTRDequeue/rearm→drop+add 重配（iv=0 与 CErr=0 两档），每档重发 0xFC05 TLV 并 dump epctx；VFIO 直通每轮 trap 恢复、核 geph5 active＋蓝牙回宿主，固件自备通道不进镜像。②HID 对照：rig 内 usb-kbd 注入按键验 [USB KEY] 周期报告收割。③P7 第十步：NVMe 多队列（请求 2 对 IO 队列、双 SQ/CQ、轮询单消费者、轮转提交，[NVME] mq 行），未实机验标注。④宿主单测 test_s115_host（interval 编码、EP DW4、NVMe doorbell 步距/队列选择）。
**判据**：宿主单测全过；KVM rig qemu_s115_test（HID 对照、NVMe mq=2 读写、CDC-ECM/BOT 回归、DHCP、SPLASH）全过；VFIO 蓝牙：[BT] dongle ok addr 非零＋hci 版本行达成，未达成带新变量证据如实记不冒充；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s115prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：宿主单测→NVMe 多队列＋蓝牙变量→构建 s115prod→KVM rig→VFIO 蓝牙→门禁→演示 demo-s115.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s115/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务（geph5 绝不停），KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证；固件不进产品镜像。
### §144.1 阶段一百一十五裁决（2026-12-22，s115prod 1f08af73819ed204，7,648,768B，未封版，fix29 仍定版）
- HID 周期对照达成（模型级如实标注）：宿主无真实 HID（lsusb 仅蓝牙），QEMU usb-kbd/usb-mouse 分 boot 对照 4/4（[HID] rpt kbd/mouse 周期报告收割通；主 rig boot 内 kbd/mouse 被塞 auto-hub 后、hub 下游未枚举，如实记）。周期端点收割通路本身无病。
- 蓝牙 HCI：未达成（预登记口径 FAIL）。VFIO 真机一轮 RESTORE-OK、蓝牙回宿主、geph5 active。四档未试变量全证伪：var1 re-doorbell、var2 Stop Endpoint＋Set TR Dequeue＋rearm（stop/deq cc 均通）、var3 drop+add 重配 iv=0/CErr=0、var4 重配 iv=1/CErr=3——每档重发 0xFC05 TLV 事件仍不动。结合 HID 对照，病在设备侧/Intel 特定序列，非周期收割通路。下一步候选：CNVi 伴随 WiFi 固件路径、usbmon 逐 TRB 对照宿主 xhci 上下文 dump、等 USB 网卡/SATA 盘真机。
- P7 第十步 NVMe 多队列达成：Set Features Number of Queues 请求 2 对、双 IO SQ/CQ、轮转提交、单消费者轮询双 CQ；rig [NVMe INIT] mq=2（QEMU num_queues=4），未实机验标注。附带：构建 restore 回滚 nvme.c 至 s97-keep 的坑已处理（keep 更新为 s115＋pre-s96 形态，s96 chunk 补丁构建时重打）。
- 验收：宿主单测 test_s115_host 20/20；KVM rig 9/9（SPLASH/DHCP/FTDI claim/TX/echo/NVME_MQ/ECM 回归/BOT 回归）＋HID 对照 boot 4/4；门禁 o153 三跑各 3/3＋o215 60/60＋o177 17/17，①未现身。demo-s115.mp4 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。
- 下一步候选：P7 第十一步（RNDIS/HDMI 音频/CDC-ACM 真设备）、蓝牙 CNVi 伴随路径、封 fix30 再试门禁、等备用机加盘真机双系统。

## §145 阶段一百一十六：P7 第十一步驱动广度＋蓝牙 CNVi 伴随 WiFi 固件路径侦察（督查发令自动衔接）
### §145.0 预登记（落盘后不事后改）
**背景**：s115prod 基线（EFI 1f08af73819ed204），fix29 定版，①挂账，封 fix30 暂缓。蓝牙病定设备侧/Intel 序列（§144.1：HID 周期对照通、四档变量证伪）。宿主复核：CNVi WiFi 8086:a370（00:14.3，iwlwifi，wlo1 DOWN 非管理口）、蓝牙固件 ibt-17-16-1.sfi operational 155-35.23；QEMU usb-net 首配置 RNDIS、次配置 CDC-ECM（§142 代码注释实证）。
**假设（待证伪）**：①RNDIS 封装控制（INIT→QUERY MAC→SET packet filter）＋44B packet 头 bulk 帧可认领并 DHCP；认领顺序 RNDIS 先行、失败回退 ECM 双配置切换，双 usb-net rig 同 boot 验两路不退化。②HDA pin cap bit7/8 可识别 HDMI/DP pin，QEMU analog codec 应报 0（真 HDMI codec 无模型、未实机验标注）。③CNVi 伴随关联：WiFi 00:14.3 单独 vfio 直通入客机（宿主 iwlwifi 缺席）时蓝牙事件行为若不变，则伴随固件加载非事件通路必要条件。
**选单**：①usb_rndis.c/.h 新驱动（描述符扫描 E0/01/03＋bulk 数据面、encapsulated 命令、netdev 注册、RX 单消费者）；②hda.c HDMI/DP pin 计数打印＋hda.h 纯解码；③vfio_rig.sh 增 --with-wifi（只绑 WiFi 不绑 RTL8111 管理口）；④宿主单测 test_s116_host（RNDIS 扫描/帧封装解析/INIT 响应解析、HDA pin cap 解码）。
**判据**：宿主单测全过；KVM rig qemu_s116_test（双 usb-net：RNDIS claim＋DHCP over RNDIS、ECM 回归 claim、BOT 回归、HDA hdmi_pins 行、SPLASH）全过；VFIO 蓝牙+WiFi：[BT] dongle ok addr 非零达成，未达成带 CNVi 关联证据如实记不冒充、每轮 trap 恢复核 geph5 active＋蓝牙/WiFi 回宿主；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s116prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：宿主单测→RNDIS/HDA→构建 s116prod→KVM rig→VFIO 蓝牙+WiFi→门禁→演示 demo-s116.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s116/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务（geph5 绝不停、RTL8111 不绑），KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证；固件不进产品镜像。
### §145.1 阶段一百一十六裁决（2026-12-22，s116prod 9d8670a9e61dbe79，7,654,400B，未封版，fix29 仍定版）
- RNDIS 认领达成：usb_rndis.c 新驱动。定罪两点：①QEMU usb-net RNDIS 配置为 CDC-ACM 形态 02/02/FF（非 E0/01/03），描述符转储实证；②QUERY InformationBufferOffset=20 时 SEND 被 stall（bufoffs==len 边界），改 0 后 MAC 查询通。INIT→QUERY MAC→SET filter→bulk 44B packet 头，DHCP over RNDIS 10.0.3.15 通。附带修复：net/serial 认领互斥（RNDIS 配置同扫 CDC-ACM、ECM 会在已认领设备上切配置）。
- ECM 回归：双 usb-net 同 boot，第二台切 CDC 配置认领 PASS，BOT PASS 不退化。
- HDMI 音频评估：hda pin cap bit7/8 计数落地，QEMU analog codec hdmi_pins=0 dp_pins=0；真 HDMI codec 无模型、未实机验标注。
- 蓝牙 CNVi 侦察：WiFi 00:14.3 单独 vfio 直通（--with-wifi，RTL8111 管理口未动）＋xHCI/AHCI 同轮，蓝牙事件仍不动（intel-tlv wait=0、四档变量 wait=0、std-ver/reset 无事件，accept 8/10 FAIL 如实记）；宿主 iwlwifi 缺席不改变蓝牙行为，伴随固件加载非事件通路必要条件。RESTORE-OK、蓝牙/WiFi 回宿主（iwlwifi）、geph5 active。
- 验收：宿主单测 test_s116_host 23/23；KVM rig 7/7；门禁 o153 三跑各 3/3＋o215 59/60（wedge 签名 0，①未现身）＋o177 17/17。demo-s116.mp4 36s 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。
- 下一步候选：P7 第十二步（CDC-ACM 真设备/CH340 认领、USB 网卡 RNDIS 真机）、蓝牙 usbmon 逐 TRB 对照、封 fix30 再试门禁、等备用机加盘/USB 网卡真机。

## §146 阶段一百一十七：P7 第十二步驱动广度＋蓝牙 usbmon 逐 TRB 对照（督查发令自动衔接）
### §146.0 预登记（落盘后不事后改）
**背景**：s116prod 基线（EFI 9d8670a9e61dbe79），fix29 定版，①挂账，封 fix30 暂缓。CDC-ACM 扫描/line coding 已落地但只验 FTDI 形态（§143.1）；CH340 仅识别未认领。蓝牙 8087:0AAA 事件 TRB 不动，HID 周期对照通、CNVi 伴随证伪（§144.1/§145.1）；宿主 usbmon 模块已载、/sys/kernel/debug/usb/usbmon 可读，bluetooth 服务 inactive，btusb 已绑。
**假设（待证伪）**：①QEMU usb-braille 为真 CDC-ACM 描述符形态（02/02 ctrl＋0A data＋bulk），现扫描/SET_LINE_CODING/SET_CONTROL_LINE_STATE/bulk TX 路径可认领实证；CH340 认领序列（vendor 读版本/写寄存器/波特率因子/握手线＋bulk）可按 ch341 协议编码、宿主单测，无模型未实机验标注。②宿主 btusb 正常初始化 URB 序列（usbmon 抓 usbreset/rebind 全程：setup 字段、端点开启顺序、interrupt URB 长度、首命令时序）与我方 guest 序列（SET_INTERFACE→ACL bulk→interrupt add→clear-halt→arm 4×256B TRB→0xFC05 TLV）逐项对照，至少一处关键差异可定罪并据此修订 bt_attach/xhci TRB 形态。
**选单**：①usbmon 抓宿主 btusb 序列存档 results/o152-fix29s117/usbmon-host.txt 并写对照表；据证据修 bt_attach（顺序/setup/TRB 长度/数量以对照为准）。②CDC-ACM：rig 加 usb-braille 验 claim＋TX；CH340 claim/init 序列落地（bulk 扫描、vendor 初始化、echo 尝试，PASS 只认回声）。③宿主单测 test_s117_host（CH340 请求编码/波特率、CDC-ACM braille 形态描述符扫描、bt 序列常量）。
**判据**：宿主单测全过；KVM rig qemu_s117_test（CDC-ACM braille claim＋TX、FTDI/ECM/BOT 回归、DHCP、SPLASH）全过；VFIO 蓝牙：[BT] dongle ok addr 非零＋hci 版本行达成，未达成带 usbmon 对照新证据如实记不冒充、每轮 trap 恢复核 geph5 active＋蓝牙回宿主；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s117prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：usbmon 对照→bt/CH340 修订→宿主单测→构建 s117prod→KVM rig→VFIO 蓝牙→门禁→演示 demo-s117.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s117/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务（geph5 绝不停、RTL8111 不绑），KVM 备用机独占 ControlMaster，固件自备通道不进镜像。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证。

### §146.1 阶段一百一十七裁决（2026-12-22）

- s117prod EFI `27f25381b6103231`（7,657,472 B，未封版，fix29 仍定版，封 fix30 暂缓）。
- CDC-ACM 真路径达成：QEMU usb-braille 无 BrlAPI 后端不附着、备用机无 dummy_hcd，改自研 usbredir 服务器（acm_redir.py）呈现真 CDC-ACM 描述符设备（1209:0001，ctrl/data 双接口），客机 claim＋SET_LINE_CODING/SET_CONTROL_LINE_STATE＋bulk TX/RX 回声 PASS（ALEX-ACM-PONG）。CH340 claim＋初始化序列落地（vendor 请求/baud regs/LCR/modem），宿主单测覆盖，未实机验、PASS 只认回声；串口驱动扩至 4 台独立 RX buffer。宿主单测 22/22。
- KVM rig 12/12（两启动：CDC-ACM/FTDI echo＋RNDIS/DHCP/ECM/BOT 回归/SPLASH）。
- 蓝牙未达成（新证据）：usbmon 226 行对照定罪 s113 的 bmRequestType=0x21 为误推——宿主 btusb 全程 0x20、无 SET_INTERFACE/CLEAR_HALT、intr 单 URB 260B 先行、ACL bulk 1028B。客机已对齐 0x20/单 TRB/260/1028/顺序；但无 SET_INTERFACE 时客机 HCI control 全超时（cc=0），恢复 SET_INTERFACE 后 control 完成、事件仍不回（TLV/四档变体/std-ver/reset 全 wait=0）。结论：recipient 不是唯一根因；下一假设客机 FS（speed=1）vs 宿主 HS、EP context interval 编码。VFIO 两轮均 trap 恢复宿主，geph5 active、蓝牙回宿主 hci0。固件自备通道不进镜像不变。
- 门禁全过：o153 3/3×3、o215 59/60、o177 17/17，①未命中（监测口径不变）。
- demo-s117.mp4 已生成并同步 GitHub demos/（ac22252）。证据 results/o152-fix29s117/（usbmon 原始+对照、rig/bt/gate/demo 日志与串口）。
- 下一步选项：P7 第十三步（蓝牙 FS/HS 与 EP context 对照，或驱动广度下一批）；封 fix30 仍暂缓待用户拍板。

## §147 阶段一百一十八：P7 第十三步蓝牙 FS/HS 与 EP context interval 对照＋驱动广度下一批（督查发令自动衔接）
### §147.0 预登记（落盘后不事后改）
**背景**：s117prod 基线（EFI 27f25381b6103231），fix29 定版，①挂账，封 fix30 暂缓。蓝牙 8087:0AAA 事件 TRB 不动；s117 usbmon 对照已对齐 0x20/单 TRB 260B/ACL 1028B，恢复 SET_INTERFACE 后 control 完成、事件仍不回。宿主复核（2026-12-22）：蓝牙在宿主亦为 FS 12M（lsusb -t 12M、sysfs speed=12），EP1 IN interrupt mps=64 bInterval=1——客机 speed=1（FS）与宿主一致，FS/HS 枚举速度差异假设先验弱。客机 interval 编码现行：speed<=2 时 iv=ceil(log2(bInterval*8))（bInterval=1→iv=3，1ms），speed>2 时 iv=bInterval（HS 规范应为 bInterval-1，慢一倍）；且 s->speed 为全局单例、后枚举设备覆盖先枚举者（多设备 rig 隐患）。s115 var3/var4 只试过 iv=0 与重编码 iv=3，raw iv=1/2/4 未试。
**假设（待证伪）**：①raw EP context interval 单变量（iv=1 HS 式、iv=2、iv=4）任一档使事件 TRB 收割，则 interval 编码定罪；全不动则 interval 证伪、病更深（设备侧/Intel 序列）。②per-slot speed＋HS iv=bInterval-1 修正不退化 HID/ECM/BOT。③QEMU usb-ccid（class 0B）与 usb-mtp（PTP class 06/01/01）可认领并完成首事务（CCID GetSlotStatus、MTP GetDeviceInfo）。
**选单**：①xhci_context per-slot speed 表＋cfg_slot、HS/SS iv=bInterval-1、纯函数 xhci_ep_interval(speed,bInterval) 入头文件供单测；xhci_hid3_intr_reconfigure_raw(idx,raw_iv,cerr) 直写 EP ctx DW0 interval。②bt_attach var5/6/7：raw iv=1/2/4 各重发 0xFC05 TLV＋epctx dump，单变量、停于首个事件。③usb_ccid.c/.h＋usb_mtp.c/.h 新驱动（描述符扫描、bulk 对、首事务、串口 PASS 行），xhci_hid3 枚举链接入，build.py 清单加两文件。④宿主单测 test_s118_host（interval 编码全速度档、CCID 报文头、MTP 容器头/解析）。
**判据**：宿主单测全过；KVM rig qemu_s118_test（CCID claim+slot status、MTP claim+device info、ECM/BOT 回归、DHCP、SPLASH）全过；VFIO 蓝牙：[BT] dongle ok addr 非零＋hci 版本行达成，未达成带 raw interval 三档新证据如实记不冒充、每轮 trap 恢复核 geph5 active＋蓝牙回宿主；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s118prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：宿主单测→interval/CCID/MTP 落地→构建 s118prod→KVM rig→VFIO 蓝牙→门禁→演示 demo-s118.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s118/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务（geph5 绝不停、RTL8111 不绑），KVM 备用机独占 ControlMaster（18822 兜底），固件自备通道不进镜像。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证。
### §147.1 阶段一百一十八裁决（2026-12-22，s118prod 31fd1312b0ff20ef，7,664,128B，未封版，fix29 仍定版）
- 蓝牙 HCI：未达成（预登记口径 FAIL）。宿主蓝牙亦 FS 12M/bInterval=1，客机 FS 枚举与宿主一致，FS/HS 速度差异假设证伪。VFIO 真机一轮：var5/6/7 raw EP-context interval=1/2/4 三档（drop+add 重配、cerr=3）各重发 0xFC05 TLV 均 wait=0，interval 编码证伪（连同 s115 iv=0/3，iv 全档不动）；std-ver/reset 无事件。trap 恢复 RESTORE-OK、蓝牙回宿主、geph5 active、无 QEMU 残留。固件自备通道不进镜像不变。
- interval 修正落地（与蓝牙无关的真 bug）：per-slot speed 表＋cfg_slot（全局 speed 被后枚举设备覆盖）、HS/SS iv=bInterval-1（旧 iv=bInterval 慢一倍）；纯函数 xhci_ep_interval 入头文件。
- P7 第十三步广度：usb_ccid.c（class 0B 认领＋GetSlotStatus，QEMU usb-ccid rx type=0x81 status=2 PASS）＋usb_mtp.c（06/01/01 认领＋GetDeviceInfo 数据 0xC9B＋响应 0x2001 PASS）；真读者/相机未实机验标注。
- 验收：宿主单测 test_s118_host 23/23；KVM rig 12/12（CCID/MTP claim+PASS、RNDIS/DHCP、ECM/BOT 回归、SPLASH×2）；门禁 o153 三跑各 3/3＋o215 首跑 harness 1500s 超时无 RESULT（boot4 已完、halt 签名 0）复跑 60/60＋o177 17/17，①未现身。demo-s118.mp4 同步 GitHub demos/。build EFI 还原 fix27。证据 results/o152-fix29s118/。
- 下一步候选：P7 第十四步（USB hub 下游枚举/route string、usb-wacom、EHCI/OHCI 控制器）、蓝牙更深设备侧（等 USB 网卡/SATA 盘真机批）、封 fix30 仍暂缓待用户拍板。

## §148 阶段一百一十九：P7 第十四步 USB hub 下游枚举/route string＋驱动广度下一批（督查发令自动衔接）
### §148.0 预登记（落盘后不事后改）
**背景**：s118prod 基线（EFI 31fd1312b0ff20ef），fix29 定版，①挂账，封 fix30 暂缓，蓝牙挂账不阻塞。已知缺口：主 rig boot 内 kbd/mouse 被塞 QEMU auto-hub 后、hub 下游未枚举（slot context route string 恒 0、hub class 09 无处理，xhci_context.c:68 实证）。备用机 QEMU 模型：usb-hub、usb-wacom-tablet、ich9-usb-ehci1/2、pci-ohci 均有。
**假设（待证伪）**：①hub 下游枚举：hub 描述符（0x29）＋Evaluate Context 写 Slot Context Hub 位/NPorts/TTT/MTT＋端口上电/复位/清 change＋下游 Address Device 带 route string（每 tier 一 nibble）＋FS/LS 在 HS hub 后带 TT slot/port（split），可枚举 hub 后 kbd 并收到 HID 报告；嵌套 hub（tier2）同路。②usb-wacom-tablet（056a）可认领配置 interrupt IN 并解析报告（digitizer 页），报告注入收到如实记、收不到只记 claim/configure 不冒充。
**选单**：①usb_hub.c/.h 新驱动（纯函数 route/speed-code/hub-desc 解析入头文件供单测；attach 递归 claim 回调、tier≤3）；usb_enum 抽 enum_common＋usb_enum_run_downstream；xhci_context prepare_address2（route/TT）＋prepare_evaluate_hub；xhci_hid3 prepare_address2/evaluate_hub＋claim_device 抽取。②usb_wacom.c/.h（056a 认领、interrupt 配置 arm、报告解析纯函数）。③宿主单测 test_s119_host（route 编码、port status speed、hub desc、wacom 报告解析）。
**判据**：宿主单测全过；KVM rig qemu_s119_test（boot1: usb-hub 后 kbd+mouse 下游枚举 claim＋HID 报告注入；boot2: 嵌套 hub 后 BOT 或 ECM 下游 claim＋wacom claim/configure＋RNDIS/DHCP 回归、SPLASH）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s119prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径，未达成如实记。
**顺序**：宿主单测→hub/wacom 落地→构建 s119prod→KVM rig→门禁→演示 demo-s119.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s119/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §148.1 阶段一百一十九裁决（2026-12-22，s119prod 8b14f5052c9a765d，7,670,272B，未封版，fix29 仍定版）
- USB hub 下游枚举达成：usb_hub.c（hub 描述符 0x29、Evaluate Context 写 Hub 位/NPorts/TTT/MTT、端口上电/复位/清 change、route string 每 tier 一 nibble、FS/LS 在 HS hub 后 TT slot/port 入 Slot Context DW2）；usb_enum 抽 enum_common＋usb_enum_run_downstream；claim_device 递归（tier≤3）。rig boot1：hub 后 kbd+mouse 下游枚举（route 1/2）＋HID 报告注入通（[HID] rpt kbd/mouse）；boot2：嵌套 hub（tier1）后 BOT 下游（route 0x11）MSC PASS sectors=0x20000。QEMU usb-hub 为 FS hub（speed=1、tt=0），HS hub split/TT 路径代码落地但未实证、真 hub 未实机验，标注。
- usb-wacom：056a 认领＋interrupt IN 配置 arm PASS（[WACOM] PASS configured，QEMU PenPartner pid=0000）；报告注入未收到（mouse_set 注入无 [WACOM] rpt），只记 claim/configure 不冒充，真 Wacom 未实机验。
- 附带修复：bt.h 三 helper（bt_intel_tlv_find/bt_intel_img_type/bt_sfi_plausible，s114 落地）曾只在备用机树、本地/GitHub 缺失，本步 rsync 覆盖备用机后构建暴露；已按 test_s114_host 向量重建入本地 bt.h，s114 宿主单测 26/26 复验。nvme.c.s97-keep 同理被覆盖、已以本地 mq 版修复。
- 验收：宿主单测 test_s119_host 21/21；KVM rig 13/13（hub 下游 kbd/mouse+HID、嵌套 BOT、wacom、RNDIS/DHCP 回归、SPLASH×2）；门禁 o153 三跑各 3/3＋o215 60/60（wedge 签名 0，①未现身）＋o177 17/17。demo-s119.mp4 49s 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。证据 results/o152-fix29s119/。
- 下一步候选：P7 第十五步（EHCI/OHCI 控制器认领、HS hub TT split 实证需 HS hub 模型或真机）、蓝牙更深设备侧（等 USB 网卡/SATA 盘真机批）、封 fix30 仍暂缓待用户拍板。
