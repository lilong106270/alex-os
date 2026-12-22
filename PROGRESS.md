# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-22）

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

## §149 阶段一百二十：P7 第十五步 EHCI/OHCI 认领＋HS hub TT 实证（督查发令自动衔接）
### §149.0 预登记（落盘后不事后改）
**背景**：s119prod 基线（EFI 8b14f5052c9a765d），fix29 定版，①挂账，封 fix30 暂缓，蓝牙挂账不阻塞。EHCI 驱动 O29/o139 已有（class 0C0320、async qTD 枚举、interrupt QH）但从未在 ich9-usb-ehci 模型上 rig 实证；OHCI（0C0310）无驱动。QEMU usb-hub 为 FS hub（s119 实证 downstream speed=1、tt=0），无 HS hub 模型，xHCI TT slot context 与 EHCI split QH 线上 split 无模型可验。
**假设（待证伪）**：①ich9-usb-ehci1＋HS usb-storage：EHCI 认领、端口 HS 启用、async 枚举出 vid/pid/class。②新 ohci.c（HCCA、control ED/TD、root hub 端口、HID interrupt ED）：pci-ohci＋usb-kbd 认领枚举、interrupt 报告注入收到。③TT/split 编码：xHCI slot ctx DW2 TT slot/port 与 EHCI split QH（hub addr/port、S-mask/C-mask）纯函数编码正确（宿主单测），hub 下游 rig 回归不退化；split 线上实证无 HS hub 模型、如实标注未实机验。
**选单**：①ohci.c/.h 新驱动（probe 0C0310、reset/operational、control 枚举、HID intr ED＋poll 入 input 队列、[OHCI] 串口行）；patch_s120_kernel/process（driver_register＋poll 挂点，build 链内应用）；build.py 清单加 ohci.c。②ehci.h/usb_hub.h 纯函数：ehci_split_qh_dw2/dw3、xhci_tt_dw2（或就近头文件），usb_hub TT 条件改走纯函数。③宿主单测 test_s120_host（OHCI ED/TD 编码、TT DW2、split QH、EHCI QH eps）。④rig qemu_s120_test 两 boot。
**判据**：宿主单测全过；KVM rig（boot1: EHCI HS storage 枚举＋xHCI hub 下游回归＋SPLASH；boot2: OHCI kbd 枚举＋HID 报告＋RNDIS/DHCP 回归＋SPLASH）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s120prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径，未达成如实记。
**顺序**：宿主单测→ohci/TT 落地→构建 s120prod→KVM rig→门禁→演示 demo-s120.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s120/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §149.1 阶段一百二十裁决（2026-12-22，s120prod 41dfdac48c5bd3e0，7,677,440B，未封版，fix29 仍定版）
- OHCI 新驱动达成：ohci.c/.h（probe 0C0310、HCR reset、HCCA、control ED/TD 枚举、HID interrupt ED＋poll 入 input 队列）；patch_s120_kernel/process 接线（driver_register＋SEAT_POLL 挂点，build 链内应用）。rig boot2 pci-ohci＋usb-kbd：controller ok ports=3 rev=0x10、FS 枚举 vid=0627 pid=0001、intr armed、报告注入 [OHCI] rpt kbd 收到。真 OHCI 硬件未实机验标注。
- EHCI 认领实证：ich9-usb-ehci1＋HS usb-storage，controller ok ports=6、HS 端口启用、async 枚举 vid=46F4 pid=0001（O29/o139 驱动首次模型 rig 实证）。
- HS hub TT：usb_hub_needs_tt/usb_hub_tt_dw2＋xhci_tt_dw2（slot ctx DW2 TT slot/port）＋ehci_qh_epcap（split S/C-mask、hub/port）纯函数落地并接线（usb_hub.c/xhci_context.c/ehci.c）；QEMU usb-hub 为 FS、无 HS hub 模型，split 线上流量未实证、真 HS hub 未实机验，如实标注。hub 下游 rig 回归 PASS（downstream=1、HID 报告通）。
- 验收：宿主单测 test_s120_host 24/24；KVM rig 14/14（EHCI HS 枚举、hub 回归、OHCI 枚举+报告、RNDIS/DHCP、SPLASH×2）；门禁 o153 三跑各 3/3＋o215 首跑 54/60（wedge 签名四 boot 全 0）复跑 56/60（halt 签名 0，①未现身，双结果均记）＋o177 17/17。demo-s120.mp4 37s 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。证据 results/o152-fix29s120/。
- 下一步候选：P7 第十六步（驱动广度下一批：EHCI bulk/MSC 认领、OHCI hub 下游、USB printer 实证）、蓝牙更深设备侧（等 USB 网卡/SATA 盘真机批）、封 fix30 仍暂缓待用户拍板。

## §150 阶段一百二十一：P7 第十六步 EHCI bulk/MSC 认领、OHCI hub 下游、USB printer 实证（督查发令自动衔接）
### §150.0 预登记（落盘后不事后改）
**背景**：s120prod 基线（EFI 41dfdac48c5bd3e0），fix29 定版，①挂账，封 fix30 暂缓，蓝牙挂账不阻塞。EHCI 只有 control 枚举＋interrupt HID、无 bulk，HS usb-storage 只枚举未认领；OHCI 只枚举根端口、无 hub 下游；usb_printer 框架在（class 07 扫描＋bulk OUT）但无 GET_DEVICE_ID/GET_PORT_STATUS，且备用机 QEMU 实查无 usb-printer 模型（-device help 无此项，2026-12-22 核实）。
**假设（待证伪）**：①EHCI async bulk qTD（DTC=1、toggle 跨传输保持）可跑 BOT：INQUIRY/TUR/READ CAPACITY/READ(10) 全通、sectors 与盘一致。②OHCI 下游：usb-hub 挂 pci-ohci、kbd 挂 hub 下游，hub class 请求（GET_HUB_DESCRIPTOR/SET_FEATURE PORT_POWER/PORT_RESET/GET_PORT_STATUS）经 OHCI control 通，下游枚举＋interrupt ED 报告注入收到。③printer：GET_DEVICE_ID（IEEE1284 解析）＋GET_PORT_STATUS 接入 attach、纯函数宿主单测；QEMU 无模型，guest claim 无实证手段，如实标注未实机验、不冒充。
**选单**：①ehci.h 纯函数 ehci_qh_epchar/ehci_qtd_token＋ehci.c bulk_xfer（async QH splice、toggle 状态）＋MSC BOT 探针（[EHCI] MSC PASS sectors=）；usb_msc.h BOT CBW/CSW 纯函数供单测与复用。②ohci.c hub 下游（ohci_enum 识别 class 09 后走 hub 流程、ohci_enum_addr 抽取带 addr/ls 参数、下游 addr 分配、[OHCI] hub downstream PASS）；ohci.h hub 请求纯编码。③usb_printer.h IEEE1284 device-id 解析＋port-status 位纯函数，usb_printer.c attach 内 GET_DEVICE_ID/GET_PORT_STATUS（xhci_hid3_control）＋[USB PRINTER] id/status 行。④宿主单测 test_s121_host。
**判据**：宿主单测全过；KVM rig qemu_s121_test（boot1: EHCI HS storage MSC PASS＋xHCI hub 回归＋SPLASH；boot2: OHCI hub 下游 kbd 枚举＋HID 报告＋RNDIS/DHCP 回归＋SPLASH）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s121prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径，未达成如实记；printer 无模型实证如实标注。
**顺序**：宿主单测→EHCI bulk/OHCI hub/printer 落地→构建 s121prod→KVM rig→门禁→演示 demo-s121.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s121/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §150.1 阶段一百二十一裁决（2026-12-22，s121prod 3edb7aefca9e31a5，7,685,632B，未封版，fix29 仍定版）
- EHCI bulk/MSC 认领达成：async bulk qTD（DTC=1、toggle 跨传输保持、ehci_qh_epchar/ehci_qtd_token 纯函数）＋BOT 探针（usb_bot_cbw/csw 纯函数入 usb_msc.h），ich9-usb-ehci1＋HS usb-storage INQUIRY/TUR/READ CAPACITY/READ(10) 全通，[EHCI] MSC PASS sectors=00020000 blksz=200。真 EHCI 硬件未实机验标注。
- OHCI hub 下游达成：ohci_enum_addr 抽取＋hub class 请求（GET_HUB_DESCRIPTOR/PORT_POWER/PORT_RESET/GET_PORT_STATUS、ohci_setup 纯编码），pci-ohci＋usb-hub（0409:55AA）下游 kbd（0627:0001）枚举＋interrupt ED 报告注入通，[OHCI] hub downstream PASS count=1。单 tier、真 hub 未实机验标注。
- USB printer：GET_DEVICE_ID（IEEE1284 MFG/MDL 解析）＋GET_PORT_STATUS 接入 attach、纯函数宿主单测；QEMU 无 usb-printer 模型（-device help 实查），guest claim 未实证、真打印机未实机验，如实标注不冒充。
- 验收：宿主单测 test_s121_host 27/27；KVM rig 16/16（EHCI MSC、xHCI hub 回归、OHCI hub 下游+HID、RNDIS/DHCP、SPLASH×2）；门禁 o153 三跑各 3/3＋o215 60/60（halt 签名 0，①未现身）＋o177 17/17。demo-s121.mp4 37.5s 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。证据 results/o152-fix29s121/。
- 下一步候选：P7 第十七步（驱动广度下一批：EHCI hub 下游、OHCI bulk/MSC、UHCI hub 下游）、蓝牙更深设备侧（等 USB 网卡/SATA 盘真机批）、封 fix30 仍暂缓待用户拍板。

## §151 阶段一百二十二：P7 第十七步 EHCI hub 下游、OHCI bulk/MSC、UHCI hub 下游实证（督查发令自动衔接）
### §151.0 预登记（落盘后不事后改）
**背景**：s121prod 基线（EFI 3edb7aefca9e31a5），fix29 定版，①挂账，封 fix30 暂缓，蓝牙挂账不阻塞。EHCI 有 control/bulk/intr 但无 hub 下游（class 09 未处理、ctrl QH epcap 无 split 编码）；OHCI 有 hub 下游但 bulk list 未启用（HC_CONTROL 无 BLE、class 08 未认领）；UHCI hub 下游代码 o141 已落地（hub_init/hub_port_attach/change 端点）但本轮 rig 口径未实证。QEMU usb-hub 为 FS hub，EHCI 上 FS hub 走非 HS 分支（PE 不置位、line status 判 FS），split 线上流量仍无 HS hub 模型。
**假设（待证伪）**：①EHCI hub 下游：hub class 请求（GET_HUB_DESCRIPTOR/PORT_POWER/PORT_RESET/GET_PORT_STATUS/清 change）经 ctrl_xfer 通，下游 kbd 枚举（addr 分配、eps 按 port status HS/LS 位）＋interrupt QH 报告注入收到；ctrl/bulk/intr QH epcap 带 hub addr/port（FS/LS split 编码接线，HS 下游 cmask=0）。②OHCI bulk：bulk list（BLE＋BLF）ED/TD 跑 BOT，usb-storage（FS）INQUIRY/TUR/READ CAPACITY/READ(10) 全通 sectors 一致，toggle 跨传输保持。③UHCI hub 下游：ich9-usb-uhci1＋usb-hub＋下游 kbd 枚举＋interrupt 报告注入收到（o141 代码 rig 实证）。
**选单**：①ehci.c ehci_enum_addr 抽取（addr/depth/hub 参数）＋ehci_hub_downstream＋ctrl_xfer/bulk_xfer/intr_setup 带 hub addr/port 写 epcap、FS/LS ctrl QH C 位；ehci.h 纯函数 ehci_hub_port_eps/connected/enabled。②ohci.c bulk_xfer（bulk ED/TD、toggle 状态）＋ohci_msc_probe（复用 usb_bot_cbw/csw）＋HC_CONTROL 加 BLE、enum class 08 认领；ohci.h 纯函数 ohci_bulk_toggle_advance。③ehci/uhci intr poll 加限量 [EHCI]/[UHCI] rpt 串口标记供 rig 判据。④宿主单测 test_s122_host。
**判据**：宿主单测全过；KVM rig qemu_s122_test 三 boot（boot1: EHCI hub 下游 kbd 枚举＋HID 报告＋SPLASH；boot2: OHCI MSC PASS＋RNDIS/DHCP 回归＋SPLASH；boot3: UHCI hub 下游 kbd 枚举＋HID 报告＋SPLASH）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s122prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径，未达成如实记；真 hub/真 EHCI/OHCI/UHCI 硬件未实机验标注。
**顺序**：宿主单测→三驱动落地→构建 s122prod→KVM rig→门禁→演示 demo-s122.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s122/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §151.1 阶段一百二十二裁决（2026-12-22，s122prod a69347901347e44b，7,694,848B，未封版，fix29 仍定版）
- OHCI bulk/MSC 认领达成：bulk list（BLE＋BLF、ED/TD、toggle 跨传输保持）＋BOT 探针，pci-ohci＋FS usb-storage INQUIRY/TUR/READ CAPACITY/READ(10) 全通，[OHCI] MSC PASS sectors=00020000 blksz=00000200。定罪两条：①bulk list 启用时原地重填 ED/TD 会被 HC 服务到半成品（duplicate CBW→CSW status 1、TD 以 CBP 未动退休 act=0，失败点漂移），改重填前清 BLE 静默、填完再置 BLE+BLF；②TUR 首跑 check condition（sense key=6 asc=29 unit attention），BOT 加 REQUEST SENSE＋重试一次恢复。真 OHCI 硬件未实机验标注。
- UHCI hub 下游实证达成：ich9-usb-uhci1＋usb-hub（0409:55AA）下游 kbd（0627:0001）枚举＋interrupt 报告注入通（[UHCI] rpt kbd），o141 hub 代码 rig 口径实证；单 tier、真 hub 未实机验标注。
- EHCI hub 下游未达成（预登记口径 FAIL，如实记）：ehci_hub_downstream＋ehci_enum_addr 抽取＋ctrl/bulk/intr QH epcap 带 hub addr/port（split 编码接线）＋FS/LS ctrl QH C 位已落地、宿主单测覆盖，但 QEMU 无 HS hub 模型、FS usb-hub 挂 EHCI 根口被 QEMU 拒启（speed mismatch 警告后 exit 1，ich9-usb-ehci1 与 usb-ehci 均然），guest claim 无实证手段，不冒充；EHCI HS MSC 回归 PASS 不退化。真 HS hub/EHCI 硬件未实机验。
- 附带：xHCI 零设备 boot 卡在 [XHCI] controller found（rig boot 无 xhci 设备时 SPLASH 不达，挂任一 xhci 设备即通），既有问题记录未修；本地 nvme.c.s97-keep 曾为旧版、rsync 覆盖备用机 mq 版致构建 FAIL，已以 mq 版修复两地。
- 验收：宿主单测 test_s122_host 20/20；KVM rig 16/24（8 项 FAIL 全为 boot1 EHCI FS hub 模型拒启，其余 EHCI HS 回归/OHCI MSC/RNDIS/DHCP/UHCI hub 下游+HID/SPLASH×3 全过）；门禁 o153 三跑各 3/3＋o215 59/60（wedge/halt 签名四 boot 全 0，①未现身）＋o177 17/17。demo-s122.mp4 39.5s 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。证据 results/o152-fix29s122/。
- 下一步候选：P7 第十八步（驱动广度下一批：EHCI FS/LS companion 路由、xHCI 零设备挂定罪、USB 网卡/SATA 盘真机批）、蓝牙更深设备侧、封 fix30 仍暂缓待用户拍板。

## §152 阶段一百二十三：P7 第十八步 EHCI FS/LS companion 路由＋xHCI 零设备 boot 卡死定罪（督查发令自动衔接）
### §152.0 预登记（落盘后不事后改）
**背景**：s122prod 基线（EFI a69347901347e44b），fix29 定版，①挂账，封 fix30 暂缓，蓝牙挂账不阻塞。EHCI CONFIGFLAG=1 抢全部端口，FS/LS 分支走 ehci_enum 直连（根口无 TT、真硬件不通，QEMU FS hub 挂 EHCI 根口被拒启 s122 实证）；PORT_OWNER 交接 companion 未实现，UHCI 只认领单个控制器且无热插重枚举。附带记录：xHCI 控制器在场但零设备时 boot 卡在 [XHCI] controller found、SPLASH 不达，挂任一设备即通，既有问题未修。
**假设（待证伪）**：①companion 路由：ich9-usb-ehci1＋ich9-usb-uhci1＋FS usb-kbd（挂 companion 物理口），EHCI 复位判 FS/LS 后置 PORT_OWNER 交还 companion，UHCI 侧（热插重枚举或启动序保证）枚举 kbd＋interrupt 报告注入通；HS usb-storage 仍 EHCI 认领不退化。②xHCI 零设备：qemu-xhci 无设备 boot 复现卡死、定罪到具体等待点（init/enumerate 内无界或超长等待），修复后零设备 boot 达 SPLASH，挂设备回归不退化。
**选单**：①ehci.c FS/LS 分支改 PORT_OWNER 交接＋[EHCI] companion handoff 串口行、ehci.h 纯函数（owner 位/line status 判速）；uhci.c  companion 热插重枚举（poll 查 CSC/新连接、地址回收）或等效机制，按复现证据选。②xhci_hid3.c/xhci_hw.c 零设备等待点修复（有界等待/跳过空端口）。③宿主单测 test_s123_host（PORTSC owner/判速纯函数、零设备判定纯函数）。
**判据**：宿主单测全过；KVM rig qemu_s123_test（boot1: EHCI+UHCI companion FS kbd 枚举＋HID 报告＋SPLASH；boot2: EHCI HS MSC 回归＋SPLASH；boot3: xHCI 零设备达 SPLASH；boot4: xHCI 挂 kbd 回归＋SPLASH）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s123prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径，未达成如实记；真 EHCI/UHCI companion 硬件未实机验标注。
**顺序**：复现两问题（s122prod）→宿主单测→落地→构建 s123prod→KVM rig→门禁→演示 demo-s123.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s123/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §152.1 阶段一百二十三裁决（2026-12-22，s123prod fa18a82379589dc7，7,695,872B，未封版，fix29 仍定版）
- companion 路由达成：EHCI FS/LS 分支改 PORT_OWNER 交接（ehci_portsc_* 纯函数、change 位掩码），UHCI 根口热插重枚举（uhci_root_attach 抽取＋uhci_intr_poll 节流扫描、断开回收 int 槽）。rig boot1 ich9 EHCI＋UHCI masterbus companion＋FS usb-kbd(usb_version=1)：[EHCI] FS/LS companion handoff→UHCI 枚举 vid=0627＋intr armed＋HID 报告注入通。真 EHCI/UHCI companion 硬件未实机验标注。定罪：QEMU companion 须 masterbus/firstport 才链接（standalone 两总线独立、EHCI 看不见 FS 设备）；usb-kbd 默认 usb_version=2 呈 HS，=1 才呈 FS。
- xHCI 零设备卡死定罪修复：xhci_hw_run 连接等待 30M 次迭代逐口 MMIO 读 PORTSC，零设备时数亿次 VM exit、boot 卡 [XHCI] controller found 数分钟（s122prod 复现 100s 未达 init ok）。改 TSC 有界等待（XHCI_CONNECT_WAIT_CYCLES=3e9、稀疏轮询、先查 CCS），rig boot3 零设备达 SPLASH，boot4 挂 kbd 回归通。
- 验收：宿主单测 test_s123_host 13/13；KVM rig 17/17（companion 交接+UHCI 枚举+HID、EHCI HS MSC 回归、xHCI 零设备 SPLASH、xHCI kbd 回归、SPLASH×4）；门禁 o153 首跑 1/3（unlock 失败、kbd 报告仅 1 次）复跑 3/3、run2/run3 各 3/3（双结果均记）＋o215 59/60（halt 签名四 boot 全 0，①未现身）＋o177 17/17。demo-s123.mp4 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。证据 results/o152-fix29s123/。
- 下一步候选：P7 第十九步（驱动广度下一批）、蓝牙更深设备侧（等 USB 网卡/SATA 盘真机批）、封 fix30 仍暂缓待用户拍板。

## §153 阶段一百二十四：P7 第十九步 AHCI NCQ、USB 音频接入 audio 门面、virtio-blk 多队列（督查发令自动衔接）
### §153.0 预登记（落盘后不事后改）
**背景**：s123prod 基线（EFI fa18a82379589dc7），fix29 定版，①挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论：AHCI 单 slot 同步 DMA EXT、无 NCQ（CAP.SNCQ/IDENTIFY w75/w76 未读）；USB 音频 UAC1 认领＋tone isoc 通（s112）但未接入 audio 门面（backend 只有 HDA/AC97，无 PCI 声卡的机器系统声音走不出去；备用机 QEMU 无 wav audiodev 后端，听感/波形捕获无手段）；virtio-blk legacy 单队列、F_MQ 未协商（QEMU virtio-blk-pci 有 num-queues 属性，2026-12-22 备用机实查）。
**假设（待证伪）**：①AHCI NCQ：CAP.SNCQ＋IDENTIFY w76 bit8 判定、w75 队列深度，FPDMA QUEUED READ/WRITE（0x60/0x61、features=count、sector-count=tag<<3、PxSACT＋PxCI 同置）4 tag 并发先全发后收，写图案→读回验→恢复原扇区（仅小盘 ≤0x40000 扇区，UAS s113 口径；大盘/无 NCQ 响亮 SKIP）。②USB 音频门面：audio backend 3=usb（HDA>AC97>USB 顺序不变），beep 走 usb_audio_tone，PCM stream begin/write/played/stop 接 isoc（格式须与设备 info 匹配 48k/2ch/16bit，否则 -1）；无 PCI 声卡 boot 中 [AUDIO] backend usb＋shell beep/pcmtest 串口证据。③virtio-blk MQ：协商 F_MQ（bit12）、读 config num_queues（offset 34），nq≥2 时 init queue1、请求轮转双队列（各自 hdr/status/bounce），启动探针 q1 读 sector0 与 q0 比对；无 MQ 回退单队列不退化。
**选单**：①ahci.h 纯函数（ncq_supported/queue_depth/ncq tag 编码）＋ahci.c NCQ 探针（per-tag cmdtbl/bounce、[AHCI] NCQ PASS/SKIP 行）。②usb_audio.h/c stream 接口＋audio.c backend 3＋shell pcmtest 命令。③virtio_blk.h 纯函数（mq config 偏移/队列选择）＋virtio_blk.c 双队列。④宿主单测 test_s124_host。
**判据**：宿主单测全过；KVM rig qemu_s124_test（boot1: AHCI NCQ PASS＋SPLASH；boot2: USB 音频 backend usb＋beep tone completions＋pcmtest stream＋SPLASH；boot3: virtio-blk num-queues=2 MQ PASS＋SPLASH；boot4: virtio-blk 默认队列回归＋AHCI 大盘 SKIP 行＋SPLASH）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s124prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径，未达成如实记；真 SATA 盘 NCQ/真 USB 声卡/真 virtio 硬件未实机验标注，USB 音频听感未验标注。
**顺序**：宿主单测→三驱动落地→构建 s124prod→KVM rig→门禁→演示 demo-s124.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s124/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §153.1 阶段一百二十四裁决（2026-12-22，s124prod 1879b4dc1a66c5bb，7,700,992B，未封版，fix29 仍定版）
- AHCI NCQ 达成：CAP.SNCQ＋IDENTIFY w76/w75 判定（纯函数入 ahci.h），FPDMA QUEUED 4 tag 并发写图案→读回验→恢复，rig boot1 [AHCI] NCQ PASS tags=4 depth=32；大盘（256MiB）响亮 SKIP（boot4）。真 SATA 盘 NCQ 未实机验标注。
- USB 音频门面达成：audio backend 3=usb（HDA>AC97>USB），beep＋PCM stream（begin/write/played/stop）接 isoc，shell pcmtest 新增；rig boot2 无 PCI 声卡 [AUDIO] backend usb＋beep tone completions＋pcmtest played=48000 全通。听感未验（QEMU 无 wav 后端）、真 USB 声卡未实机验标注；UAC 音量控制未做（shadow volume）。
- virtio-blk MQ 达成：协商 F_MQ、config num_queues=2、双队列轮转（各自 hdr/status/bounce）、q1 读 sector0 与 q0 比对 [VIRTIO-BLK] MQ PASS；默认队列 boot 回归 INIT PASS、无 MQ FAIL。真 virtio 硬件未实机验标注。
- 验收：宿主单测 test_s124_host 18/18；KVM rig 20/20；门禁 o153 run1/run2 各 3/3、**run3 1/3 ①冻结签名命中**（browser nav 全灭、F64HB h3 冻结 0x288C 而 h1/park 攀升、shell/beat 未冻，串口存档 o153-run3-serial.log），复跑 run3b 3/3（双结果均记，s123 口径）；o215 60/60＋o177 17/17。①实捕累计 4 例，挂账不变。demo-s124.mp4 61.5s 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留，geph5 未动。证据 results/o152-fix29s124/。
- 附带：rig/demo 首跑三处 harness 坑（造盘须 sudo、证据目录 root 属主、demo 盘镜像 write lock 共用冲突）均已修并重跑，产品代码无改动。
- 下一步候选：P7 第二十步（驱动广度下一批）、蓝牙更深设备侧（等 USB 网卡/SATA 盘真机批）、封 fix30 仍暂缓待用户拍板。

## §154 阶段一百二十五：P7 第二十步 virtio-scsi、AHCI ATAPI 光驱、virtio-balloon（督查发令自动衔接）
### §154.0 预登记（落盘后不事后改）
**背景**：s124prod 基线（EFI 1879b4dc1a66c5bb），fix29 定版，①实捕累计 4 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-22 本地树+备用机 QEMU 8.2.2 实查）：virtio-scsi 无驱动（VM 存储常见、QEMU virtio-scsi-pci+scsi-hd 模型在）；AHCI/IDE 均跳过 ATAPI（ahci.c P_SIG 只认 0x00000101、ide.c ATAPI 签名跳过，光驱常见、QEMU ide-cd 模型在）；virtio-balloon 无驱动（VM 内存气球常见、QEMU virtio-balloon-pci 模型在）。virtio modern/legacy 传输层现成（virtio.c）。
**假设（待证伪）**：①virtio-scsi：modern 传输协商 VERSION_1，request queue（index 2）发 virtio_scsi_cmd_req（lun/tag/cdb）＋resp，INQUIRY/READ CAPACITY(10)/READ(10) 全通，sector0 魔数 ALEXS125 校验、sectors 与 rig 盘一致，注册 block 设备（512B）。②AHCI ATAPI：P_SIG=0xEB140101 认领，PACKET(0xA0) FIS features=1 DMA、byte-count-limit、cmdhdr A 位、CDB@cmdtbl+0x40，INQUIRY/READ CAPACITY/READ(10)（2048B 扇区）全通，LBA0 魔数 ALEXCD125 校验，注册只读 block 设备（2048B，write 响亮 false）；ATA 磁盘路径不退化。③virtio-balloon：legacy 传输协商 F_STATS_VQ，config num_pages/actual 读写，inflate 16 页（pfn 数组）→actual=16、deflate→actual=0、stats queue 请求完成。
**选单**：①virtio_scsi.h/c（纯函数：req/resp 布局、lun 编码、capacity 解析）＋kernel.c init 接线＋build.py files。②ahci.h 纯函数（atapi sig 判定、packet FIS 字段、capacity 解析）＋ahci.c ATAPI 分支。③virtio_balloon.h/c（纯函数：pfn 编码、stats tag）＋kernel.c/build.py 接线。④宿主单测 test_s125_host。
**判据**：宿主单测全过；KVM rig qemu_s125_test（boot1: virtio-scsi PASS sectors 一致+魔数+SPLASH；boot2: AHCI ATAPI PASS+魔数+SPLASH；boot3: virtio-balloon PASS actual 往返+SPLASH；boot4: AHCI ATA 磁盘回归 NCQ PASS+SPLASH）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s125prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 virtio-scsi/真 SATA 光驱/真 balloon 硬件未实机验标注。
**顺序**：宿主单测→三驱动落地→构建 s125prod→KVM rig→门禁→演示 demo-s125.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s125/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §154.1 阶段一百二十五裁决（2026-12-22，s125prod 6c983bc2dc35c840，7,708,672B，未封版，fix29 仍定版）
- virtio-scsi 达成：modern 传输 request queue，INQUIRY/TUR（unit attention REQUEST SENSE 清除）/READ CAPACITY/READ(10) 全通，rig boot1 [VIRTIO-SCSI] PASS sectors=0x20000 magic=1，注册 512B block 设备。定罪：描述符链顺序须 req→resp→data，resp 末位时 QEMU 把 inquiry 数据写进 resp 缓冲、resp 结构写进 data 缓冲（residual=0x48 实证）。真 virtio-scsi 硬件未实机验标注。
- AHCI ATAPI 光驱达成：P_SIG=0xEB140101 认领，PACKET DMA INQUIRY/READ CAPACITY/READ(10)，rig boot2 [AHCI ATAPI] PASS sectors=0x8000 magic=1，注册只读 2048B block 设备；ATA NCQ 回归 PASS 不退化。附带修复：fs 扫描/GPT/FAT32/ext2/exFAT 的 block_size 守卫由 >=512 改 ==512——2048B 设备曾被 GPT 扫描读进 512B 栈缓冲撑爆、boot fault（F57V11 rip=0x1000 两跑同址实证）。真 SATA 光驱未实机验标注。
- virtio-balloon 部分达成：inflate 16 页→actual=16、deflate→actual=0 往返 PASS（rig boot3）；stats queue 已 post 但 QEMU 侧 HMP info balloon 与 QMP query-balloon 均未触发完成（stats_used=-1），预登记 stats 完成项未达成如实记。真 balloon 硬件未实机验标注。
- 验收：宿主单测 test_s125_host 17/17；KVM rig 15/15（过程 12/14→13/15→14/15→15/15 逐跑定罪，失败串口存档）；门禁 o153 三跑各 3/3＋o215 59/60（halt 签名全 0，①未现身，实捕累计仍 4 例）＋o177 17/17。demo-s125.mp4 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留，geph5 未动。证据 results/o152-fix29s125/。
- 下一步候选：P7 第二十一步（驱动广度下一批：virtio-console/vsock/balloon stats 定罪、ne2k/pcnet、Bochs VGA modeset）、蓝牙更深设备侧（等 USB 网卡/SATA 盘真机批）、封 fix30 仍暂缓待用户拍板。

## §155 阶段一百二十六：P7 第二十一步 virtio-console、ne2k_pci、balloon stats 定罪（督查发令自动衔接）
### §155.0 预登记（落盘后不事后改）
**背景**：s125prod 基线（EFI 6c983bc2dc35c840），fix29 定版，①实捕累计 4 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-22 本地树+备用机 QEMU 实查）：virtio-console 无驱动（VM 串口控制台常见，virtio-serial-pci+virtconsole 模型在）；ne2k 无驱动（DP8390 兼容网卡极常见，ne2k_pci 10ec:8029 模型在，netdev 外部注册接口现成 s100）；balloon stats s125 未完成（stats 已 post，HMP info balloon/QMP query-balloon 均未触发完成，stats_used=-1）。vsock 需 host AF_VSOCK 监听+信用流控、Bochs VGA modeset 与 GOP 显示冲突，本批不选、留候选。
**假设（待证伪）**：①virtio-console：modern 传输只协商 VERSION_1（不协商 MULTIPORT，port0 rx 队列 0/tx 队列 1），guest TX 发 ALEXS126、rig 经 chardev socket 收到后回 PING126，guest RX 收齐匹配，[VIRTIO-CONSOLE] PASS。②ne2k：DP8390 页寄存器初始化（ring 0x40-0x80、TX 页 0x40、promisc off/accept broadcast+multicast? 以 datasheet 为准）、MAC 读 PROM、remote DMA 收发，注册 netdev 外部后端，唯一 NIC 时 DHCP 拿 10.0.2.15。③balloon stats：QEMU 侧 stats 完成由设备属性 stats-polling-interval 周期请求触发（非 monitor 查询），rig 带 virtio-balloon-pci,stats-polling-interval=1 后 s125 既有 post+poll 路径 stats_used>0 且 stat0_tag 非零。
**选单**：①virtio_console.h/c（纯函数：队列选择/匹配判定）＋kernel 接线。②ne2k.h/c（纯函数：id 匹配/ring 指针推进/包头解析）＋net_init 接线（patch_s126_net）。③balloon 驱动不改或按定罪证据最小改。④宿主单测 test_s126_host。
**判据**：宿主单测全过；KVM rig qemu_s126_test（boot1: virtio-console PASS+SPLASH；boot2: ne2k 唯一 NIC DHCP ip=10.0.2.15+SPLASH；boot3: balloon PASS 且 stats_used 非 FFFFFFFF+SPLASH；boot4: virtio-scsi 回归 PASS+SPLASH）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s126prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 virtio-console/真 NE2000/真 balloon 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s126prod→KVM rig→门禁→演示 demo-s126.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s126/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §155.1 阶段一百二十六裁决（2026-12-22，s126prod b5cb30c682187d76，7,714,304B，未封版，fix29 仍定版）
- virtio-console 达成：modern 传输只协商 VERSION_1（单 port，rx 队列 0/tx 队列 1），guest TX ALEXS126 经 chardev socket 到 rig、rig 回 PING126、guest RX 收齐，rig boot1 [VIRTIO-CONSOLE] PASS tx=0 rx=7，宿主侧收到 ALEXS126 双向实证。真 virtio-console 硬件未实机验标注；MULTIPORT/控制队列未做。
- ne2k 达成：DP8390 页寄存器初始化、PROM 读 MAC、remote DMA 收发、netdev 外部注册，唯一 NIC 时 DHCP 拿 10.0.2.15（rig boot2）。定罪：QEMU ne2k 接收计数不含 CRC（count=头+帧），按真硬件减 8 截断 UDP 尾 4 字节致 DHCP offer BADCKSUM；改减 4（真硬件多带 CRC 尾巴、栈按 IP 长度容忍）。真 NE2000 未实机验标注。
- balloon stats 定罪达成（预登记机制修正如实记）：s125 未完成真因两层——①stats 完成由 guest-stats-polling-interval 周期请求触发，monitor 查询不触发（属性名 stats-polling-interval 不存在、QEMU 拒启实证）；②stats 缓冲由 guest 填充 tag/value、device 消费，完成 len=0 为设计语义，预登记 stats_used>0 假设证伪。驱动改填充 free/total/available（arena 口径，PMM 无 total API）后 rig boot3 stats 完成 stats_used=0 stat0_tag=4（s125 基线为不完成 -1）；QMP query-balloon 未暴露 guest stats 字段（guest-stats 间隔默认 0），如实记。真 balloon 硬件未实机验标注。
- 验收：宿主单测 test_s126_host 15/15；KVM rig 15/15（过程逐跑定罪：ne2k BADCKSUM、balloon 属性名、stats 方向，失败串口存档）；门禁 o153 三跑各 3/3＋**o215 首跑超时 rc=124、①冻结签名命中**（boot4 h1 冻结 0x131B1 而 h2/h3/park 攀升、shell/beat 未冻，串口存档 o215-boot4-serial.log），复跑 o215-r2 **60/60**（双结果均记）＋o177 17/17。**①实捕累计 5 例**，挂账不变。demo-s126.mp4 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留，geph5 未动。证据 results/o152-fix29s126/。附带：Tailscale 隧道中途断、改 18822 直连完成门禁后半与演示。
- 下一步候选：P7 第二十二步（驱动广度下一批：vsock、pcnet、Bochs VGA modeset、virtio-console MULTIPORT）、蓝牙更深设备侧（等 USB 网卡/SATA 盘真机批）、封 fix30 仍暂缓待用户拍板。
