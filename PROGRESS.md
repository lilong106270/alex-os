# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-26）

**达成**：宿主单测 8/8（本地＋备用机双跑）；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s176prod EFI 5dc49ef0122135dd（7,957,504B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s176/（21 文件，含 rig-diag1/demo-serial）。连接注记：ControlMaster socket 缺失，本阶段 18822 直连（自建复用主连接，门禁中途 SSH 断管一次、门禁进程在备用机续跑完成）。
- addr-face（地址位宽）：phys=00000027 virt=00000030 PASS（rig+demo）。仅 cpuid 读。
- extfeat-face（NX/LM/RDTSCP）：edx=2C100800 rdtscp=00000001 PASS（rig+demo）。仅 cpuid 读。
- feat7-face（leaf7 AVX2/BMI2/SMEP/SMAP）：ebx=009C47AB ecx1=F7FAB223 smep=00000001 smap=00000001 PASS（rig+demo）。仅 cpuid 读。**机制修正**：原选 monitor-face 首版 rig 9/11 静默（rig-diag1 存档），guest leaf1 ECX=F7FAB223 bit3=0——KVM 掩盖 MONITOR 位（宿主 flags 有 monitor），monitor-face 未达成如实记、换 feat7-face，判据结构不变。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 58/60；o177 17/17。**①未现身，确认实捕累计仍 42 例**，挂账不变。判据未改。
**演示**：demo-s176.mp4 234430B、68 秒真屏实录（帧核验桌面 640x480/3989 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第七十二步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §206 阶段一百七十七：P7 第七十二步 dcache-face、xtopo-face、thermal-face（督查发令自动衔接）
### §206.0 预登记（落盘后不事后改）
**背景**：s176prod 基线（EFI 5dc49ef0122135dd），fix29 定版，①确认实捕累计 42 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失、18822 通、geph5 active、无 QEMU 残留、检查点两端 sha 一致 048b694144fd1f1d、宿主 CPU flags 含 dts/arat/xtopology/arch_perfmon）：xen-platform 需 Xen guest 本批不选（如实记）；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：deterministic-cache face（CPUID leaf4 sub0 类型/层级/行大小/ways/sets，s175 只覆盖 leaf 0x80000005/06 几何）；extended-topology face（CPUID leaf 0xB sub0 shift/逻辑数/层级类型，s175 只覆盖 leaf1 EBX 拓扑）；thermal/power face（CPUID leaf6 EAX DTS/ARAT，认领面未覆盖）。本批选 dcache-face（确定性缓存面）+xtopo-face（扩展拓扑面）+thermal-face（热管理面）。
**假设（待证伪）**：①dcache-face：leaf0 max>=4，leaf4 sub0 EAX[4:0] 类型=1（data）且 EAX[7:5] 层级>=1，EBX[11:0]+1 行大小>=16，[DCACHE-FACE] PASS（ways/sets 照打印）；不符静默。仅 cpuid 读。②xtopo-face：max>=0xB，leaf 0xB sub0 EBX[15:0] 逻辑数>=1 且 ECX[15:8] 层级类型!=0，[XTOPO-FACE] PASS（shift 照打印）；不符静默。仅 cpuid 读。③thermal-face：max>=6，leaf6 EAX DTS(bit0) 或 ARAT(bit2) 至少一位（仪器 CPU 特性门控审计），[THERMAL-FACE] PASS（eax/ecx 照打印）；不支持/不符静默。仅 cpuid 读，未写 MSR。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①dcache_face.h/c（纯函数：max/type/level/line 判定）②xtopo_face.h/c（纯函数：max/逻辑数/层级类型判定）③thermal_face.h/c（纯函数：max/DTS/ARAT 判定）④patch_s177_kernel 接线+build.py files ⑤宿主单测 test_s177_host。
**判据**：宿主单测全过；KVM rig qemu_s177_test（boot1: q35，DCACHE-FACE PASS+XTOPO-FACE PASS+THERMAL-FACE PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s177prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真缓存/真拓扑/真热管理硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s177prod→KVM rig→门禁→演示 demo-s177.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s177/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §206.1 裁决（2026-12-26 收官）
**达成**：宿主单测 6/6（本地＋备用机双跑）；KVM rig 11/11 首跑即通（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s177prod EFI 1a0b234a1a1c5e1e（7,958,528B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s177/（21 文件，含 build-diag0/demo-serial）。连接注记：ControlMaster socket 缺失，本阶段 18822 直连（自建复用主连接）。过程：构建首发因克隆脚本 sed 把 patch_s176_kernel 引用误改 s177、s176 接线被跳过而锚点 assert 失败（build-diag0 存档），修正后重发全过。
- dcache-face（确定性缓存）：type=00000001 level=00000001 line=00000040 ways=00000008 sets=00000040 PASS（rig+demo）。仅 cpuid 读。
- xtopo-face（扩展拓扑）：shift=00000000 logical=00000001 leveltype=00000001 PASS（rig+demo）。仅 cpuid 读。
- thermal-face（热管理）：eax=00000004 ecx=00000000 dts=00000000 arat=00000001 PASS（rig+demo，DTS 被 KVM 掩盖、ARAT 位达成，预登记二选一判据）。仅 cpuid 读，未写 MSR。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 59/60；o177 17/17。**①未现身，确认实捕累计仍 42 例**，挂账不变。判据未改。
**演示**：demo-s177.mp4 220899B、59 秒真屏实录（帧核验桌面 640x480/3986 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第七十三步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §207 阶段一百七十八：P7 第七十三步 perfmon-face、xstate-face、cachedesc-face（督查发令自动衔接）
### §207.0 预登记（落盘后不事后改）
**背景**：s177prod 基线（EFI 1a0b234a1a1c5e1e），fix29 定版，①确认实捕累计 42 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失、18822 通、geph5 active、无 QEMU 残留、检查点两端 sha 一致 c0d310113bc0f475、宿主 CPU flags 含 arch_perfmon/intel_pt/xsaveopt/xsaves/mpx/clflushopt）：xen-platform 需 Xen guest 本批不选（如实记）；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：arch-perfmon face（CPUID leaf 0xA 版本/通用计数器数/位宽，认领面未覆盖）；xstate face（CPUID leaf 0xD sub1 XSAVEOPT/XSAVES 特性位，s172 只覆盖 XCR0 有效位）；cache-descriptor face（CPUID leaf2 描述符迭代数/描述符字节，s175 只覆盖 leaf 0x80000005/06 几何、s177 只覆盖 leaf4 确定性缓存）。本批选 perfmon-face（性能监视面）+xstate-face（扩展状态特性面）+cachedesc-face（缓存描述符面）。
**假设（待证伪）**：①perfmon-face：leaf0 max>=0xA，leaf 0xA EAX[7:0] 版本>=1 且 EAX[15:8] 通用计数器数>=1，[PERFMON-FACE] PASS（位宽 EAX[23:16]/固定计数器 EDX[4:0] 照打印）；不符静默。仅 cpuid 读，未写 PMC MSR。②xstate-face：max>=0xD 且 leaf1 ECX XSAVE(bit26) 门控（仪器 CPU 特性门控审计），leaf 0xD sub1 EAX XSAVEOPT(bit0) 或 XSAVES(bit3) 至少一位，[XSTATE-FACE] PASS（eax/ebx 照打印）；不支持/不符静默。仅 cpuid 读，未写 XCR0/XSS。③cachedesc-face：max>=2，leaf2 EAX[7:0] 迭代数>=1 且 EAX[31:8]/EBX/ECX/EDX 描述符字节至少一字节非零且非 0x00 填充，[CACHEDESC-FACE] PASS（四寄存器照打印）；不符静默。仅 cpuid 读。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①perfmon_face.h/c（纯函数：max/版本/计数器判定）②xstate_face.h/c（纯函数：门控/XSAVEOPT/XSAVES 判定）③cachedesc_face.h/c（纯函数：max/迭代数/描述符判定）④patch_s178_kernel 接线+build.py files ⑤宿主单测 test_s178_host。
**判据**：宿主单测全过；KVM rig qemu_s178_test（boot1: q35，PERFMON-FACE PASS+XSTATE-FACE PASS+CACHEDESC-FACE PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s178prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 perfmon/真 XSAVE/真缓存描述符硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s178prod→KVM rig→门禁→演示 demo-s178.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s178/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §207.1 裁决（2026-12-26 收官）
**达成**：宿主单测 6/6（本地＋备用机双跑）；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS；过程 rig 首发 monitor socket 缺失 FileNotFound、rig-diag0 存档后重发全过）；s178prod EFI aa4b7895431426c1（7,960,064B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s178/（28 文件，含 rig-diag0、o215 r1/r2/r3 串口与 demo-serial）。连接注记：ControlMaster socket 缺失，本阶段 18822 直连（自建复用主连接）。
- perfmon-face（arch perfmon）：ver=00000002 counters=00000008 width=00000030 fixed=00000003 PASS（rig+demo）。仅 cpuid 读，未写 PMC MSR。
- xstate-face（XSAVEOPT/XSAVES）：eax=0000000F ebx=00000240 xsaveopt=00000001 xsaves=00000001 PASS（rig+demo，CPUID XSAVE 门控）。仅 cpuid 读，未写 XCR0/XSS。
- cachedesc-face（leaf2 描述符）：iters=00000001 eax=00000001 ebx=00000000 ecx=0000004D edx=002C307D PASS（rig+demo）。仅 cpuid 读。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 r1 boot4 停滞 rc=124 超时、r2 boot3 nav 停滞 rc=124 超时（两跑均①浏览器/TCP 停滞签名、VGPU flush 推进），r3 60/60 满分，三结果均记；o177 17/17。**①确认实捕累计 44 例**（本阶段 +2），挂账不变。判据未改。
**演示**：demo-s178.mp4 239738B、69 秒真屏实录（帧核验桌面 640x480/3980 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第七十四步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §208 阶段一百七十九：P7 第七十四步 freq-face、tscratio-face、xsavesize-face（督查发令自动衔接）
### §208.0 预登记（落盘后不事后改）
**背景**：s178prod 基线（EFI aa4b7895431426c1），fix29 定版，①确认实捕累计 44 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失、18822 通、geph5 active、无 QEMU 残留、检查点两端 sha 一致 4d216bd12bde0332、宿主 i5-9500T flags 含 arch_perfmon/intel_pt/xsave/xsaveopt/xsaves）：xen-platform 需 Xen guest 本批不选（如实记）；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：processor-frequency face（CPUID leaf 0x16 base/max/bus MHz，认领面未覆盖）；TSC-ratio face（CPUID leaf 0x15 denominator/numerator/crystal Hz，s170 只覆盖 rdtsc/invariant 位）；xsave-size face（CPUID leaf 0xD sub0 enabled/max XSAVE area size，s172 只覆盖 XCR0 有效位、s178 只覆盖 sub1 特性位）。本批选 freq-face（处理器频率面）+tscratio-face（TSC 比率面）+xsavesize-face（XSAVE 尺寸面）。
**假设（待证伪）**：①freq-face：leaf0 max>=0x16，leaf 0x16 EAX[15:0] base MHz>=100 且 EBX[15:0] max MHz>=base，[FREQ-FACE] PASS（bus ECX 照打印）；不符静默。仅 cpuid 读。②tscratio-face：max>=0x15，leaf 0x15 EAX denominator>=1 且 EBX numerator>=1，[TSCRATIO-FACE] PASS（crystal ECX 照打印）；不符静默。仅 cpuid 读。③xsavesize-face：max>=0xD 且 leaf1 ECX XSAVE(bit26) 门控（仪器 CPU 特性门控审计），leaf 0xD sub0 EAX enabled size>=512 且 EBX max size>=EAX，[XSAVESIZE-FACE] PASS（ecx/edx 照打印）；不支持/不符静默。仅 cpuid 读，未写 XCR0。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①freq_face.h/c（纯函数：max/base/max 判定）②tscratio_face.h/c（纯函数：max/denominator/numerator 判定）③xsavesize_face.h/c（纯函数：门控/size 判定）④patch_s179_kernel 接线+build.py files ⑤宿主单测 test_s179_host。
**判据**：宿主单测全过；KVM rig qemu_s179_test（boot1: q35，FREQ-FACE PASS+TSCRATIO-FACE PASS+XSAVESIZE-FACE PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s179prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真频率/真 TSC 比率/真 XSAVE 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s179prod→KVM rig→门禁→演示 demo-s179.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s179/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §208.1 裁决（2026-12-26 收官）
**达成**：宿主单测 6/6（本地＋备用机双跑）；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s179prod EFI 97a2e6c849250f09（7,962,112B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s179/（35 文件，含 rig-diag1、o215 r1/r2/r3 串口与 demo-serial）。连接注记：ControlMaster socket 缺失，本阶段 18822 直连（自建复用主连接）。
- feat7d-face（leaf7 EDX）：edx=BC000400 spec=00000001 archcap=00000001 PASS（rig+demo）。仅 cpuid 读。
- miscenable-face（IA32_MISC_ENABLE）：v=0000000000000001 PASS（rig+demo，CPUID MSR 门控）。仅 rdmsr 未写 MSR。
- xsavesize-face（leaf 0xD sub0 尺寸）：valid=0000001F enabled=00000240 max=00000440 PASS（rig+demo，CPUID XSAVE 门控）。仅 cpuid 读，未写 XCR0。**机制修正**：原选 freq-face（leaf 0x16）/tscratio-face（leaf 0x15）首版 rig 7/11 全零 FAIL（KVM 掩盖频率/TSC 比率叶，rig-diag1 存档），未达成如实记、换 feat7d-face+miscenable-face；xsavesize 首版字段映射误（EAX 实为 valid 位、EBX enabled size、ECX max size），重映射后达成，判据结构不变。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 r1 boot1 nav 停滞 rc=124 超时、r2 53/60（boot4 nav 停滞）、r3 56/60 达判据，三结果均记；o177 17/17。**①确认实捕累计 47 例**（本阶段 +3），挂账不变。判据未改。
**演示**：demo-s179.mp4 259676B、78.5 秒真屏实录（帧核验桌面 640x480/3961 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第七十五步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §209 阶段一百八十：P7 第七十五步 archcap-msr、icache-face、extecx-face（督查发令自动衔接）
### §209.0 预登记（落盘后不事后改）
**背景**：s179prod 基线（EFI 97a2e6c849250f09），fix29 定版，①确认实捕累计 47 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失、18822 通、geph5 active、无 QEMU 残留、检查点两端 sha 一致 84929ecae5ea33d4、宿主 i5-9500T flags 含 arch_capabilities/lahf_lm/abm/3dnowprefetch）：xen-platform 需 Xen guest 本批不选（如实记）；KVM 掩盖的频率/TSC 比率叶（leaf 0x15/0x16，s179 已证伪）不重复选；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：arch-capabilities MSR face（IA32_ARCH_CAPABILITIES MSR 0x10A，s179 只覆盖 leaf7 EDX arch_cap 门控位本身）；instruction-cache face（CPUID leaf4 sub1 type/level/line，s177 只覆盖 sub0 data cache）；extended-ECX face（CPUID leaf 0x80000001 ECX LAHF/LZCNT/PREFETCHW，s176 只覆盖同叶 EDX）。本批选 archcap-msr（架构能力 MSR 面）+icache-face（指令缓存面）+extecx-face（扩展 ECX 面）。
**假设（待证伪）**：①archcap-msr：leaf0 max>=7 且 leaf7 sub0 EDX arch_cap(bit29) 门控（仪器 CPU 特性门控审计，s179 rig 已证 guest 该位=1），rdmsr 0x10A 值非零，[ARCHCAP-MSR] PASS（v/rdcl_no bit0 照打印）；不支持/不符静默。仅 rdmsr 未写 MSR。②icache-face：max>=4，leaf4 sub1 EAX[4:0] 类型=2（instruction）且 EAX[7:5] 层级>=1，EBX[11:0]+1 行大小>=16，[ICACHE-FACE] PASS（ways/sets 照打印）；不符静默。仅 cpuid 读。③extecx-face：max_ext>=0x80000001，leaf 0x80000001 ECX LAHF(bit0) 或 LZCNT(bit5) 至少一位，[EXTECX-FACE] PASS（ecx/prefetchw bit8 照打印）；不符静默。仅 cpuid 读。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①archcap_msr.h/c（纯函数：门控/值判定）②icache_face.h/c（纯函数：max/type/level/line 判定）③extecx_face.h/c（纯函数：max_ext/LAHF/LZCNT 判定）④patch_s180_kernel 接线+build.py files ⑤宿主单测 test_s180_host。
**判据**：宿主单测全过；KVM rig qemu_s180_test（boot1: q35，ARCHCAP-MSR PASS+ICACHE-FACE PASS+EXTECX-FACE PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s180prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 arch-capabilities/真指令缓存/真扩展特性硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s180prod→KVM rig→门禁→演示 demo-s180.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s180/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §209.1 裁决（2026-12-26 收官）
**达成**：宿主单测 6/6（本地＋备用机双跑）；KVM rig 11/11 首跑即通（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s180prod EFI 54e550dd16d4bb45（7,963,648B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s180/（20 文件，含 demo-serial 与 build/rig/gate/demo 日志）。连接注记：ControlMaster socket 缺失，本阶段 18822 直连（自建复用主连接）。
- archcap-msr（IA32_ARCH_CAPABILITIES）：v=000000000400004C rdcl_no=00000000 PASS（rig+demo，CPUID leaf7 EDX arch_cap 门控）。仅 rdmsr 未写 MSR。
- icache-face（leaf4 sub1 指令缓存）：type=00000002 level=00000001 line=00000040 ways=00000008 sets=00000040 PASS（rig+demo）。仅 cpuid 读。
- extecx-face（0x80000001 ECX）：ecx=00000121 lahf=00000001 lzcnt=00000001 prefetchw=00000001 PASS（rig+demo）。仅 cpuid 读。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 59/60；o177 17/17。**①未现身，确认实捕累计仍 47 例**，挂账不变。判据未改。
**演示**：demo-s180.mp4 198747B、69 秒真屏实录（帧核验桌面 800x600、终端 netdev 输出），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/（a630732，含三驱动源码）。下一步选项：P7 第七十六步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §210 阶段一百八十一：P7 第七十六步 l2cache-face、specctrl-msr、feat1c-face（督查发令自动衔接）
### §210.0 预登记（落盘后不事后改）
**背景**：s180prod 基线（EFI 54e550dd16d4bb45），fix29 定版，①确认实捕累计 47 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失、18822 通、geph5 active、无 QEMU 残留、检查点两端 sha 一致 b02702ab14cc7269、宿主 i5-9500T flags 含 clflush/clflushopt/md_clear/ssbd）：xen-platform 需 Xen guest 本批不选（如实记）；KVM 掩盖的频率/TSC 比率叶（leaf 0x15/0x16，s179 已证伪）不重复选；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：L2-cache face（CPUID leaf4 sub2 type/level/line，s177 只覆盖 sub0 data、s180 只覆盖 sub1 instruction）；spec-ctrl MSR face（IA32_SPEC_CTRL MSR 0x48，s179 只覆盖 leaf7 EDX spec_ctrl 门控位本身）；leaf1-ECX face（CPUID leaf1 ECX SSE3/SSSE3/SSE4.1/SSE4.2/POPCNT，cpuid-face 只覆盖 max/vendor/family/model）。本批选 l2cache-face（二级缓存面）+specctrl-msr（投机控制 MSR 面）+feat1c-face（leaf1 ECX 特性面）。
**假设（待证伪）**：①l2cache-face：max>=4，leaf4 sub2 EAX[4:0] 类型=3（unified）且 EAX[7:5] 层级=2，EBX[11:0]+1 行大小>=16，[L2CACHE-FACE] PASS（ways/sets 照打印）；不符静默。仅 cpuid 读。②specctrl-msr：max>=7 且 leaf7 sub0 EDX spec_ctrl(bit26) 门控（仪器 CPU 特性门控审计，s179 rig 已证 guest 该位=1），rdmsr 0x48 成功读回（值照打印、IBRS bit0/SSBD bit2 照打印），[SPECCTRL-MSR] PASS；不支持静默。仅 rdmsr 未写 MSR。③feat1c-face：max>=1，leaf1 ECX SSE3(bit0)/SSSE3(bit9)/SSE4.1(bit19)/SSE4.2(bit20)/POPCNT(bit23) 至少三位，[FEAT1C-FACE] PASS（ecx 照打印）；不符静默。仅 cpuid 读。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①l2cache_face.h/c（纯函数：max/type/level/line 判定）②specctrl_msr.h/c（纯函数：门控/IBRS/SSBD 判定）③feat1c_face.h/c（纯函数：max/特性位计数判定）④patch_s181_kernel 接线+build.py files ⑤宿主单测 test_s181_host。
**判据**：宿主单测全过；KVM rig qemu_s181_test（boot1: q35，L2CACHE-FACE PASS+SPECCTRL-MSR PASS+FEAT1C-FACE PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s181prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 L2 缓存/真 spec-ctrl/真 leaf1 特性硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s181prod→KVM rig→门禁→演示 demo-s181.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s181/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §210.1 裁决（2026-12-26 收官）
**达成**：宿主单测 6/6（本地＋备用机双跑）；KVM rig 11/11 首跑即通（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s181prod EFI 539e5bd069513b44（7,965,696B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s181/（33 文件，含 o215 r1/r2/r3 串口与 demo-serial）。连接注记：ControlMaster socket 缺失，本阶段 18822 直连（门禁/o215 复跑中途 SSH 断管两次，远程进程续跑完成）。
- l2cache-face（leaf4 sub2 L2 缓存）：type=00000003 level=00000002 line=00000040 ways=00000010 sets=00001000 PASS（rig+demo）。仅 cpuid 读。
- specctrl-msr（IA32_SPEC_CTRL）：v=0000000000000000 ibrs=00000000 ssbd=00000000 PASS（rig+demo，CPUID leaf7 EDX spec_ctrl 门控）。仅 rdmsr 未写 MSR。
- feat1c-face（leaf1 ECX）：ecx=F7FAB223 sse3=1 ssse3=1 sse41=1 sse42=1 popcnt=1 PASS（rig+demo）。仅 cpuid 读。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 r1 boot2 nav 停滞后 rc=124 超时（B3 halt signatures 1）、r2 boot2 nav 停滞 rc=124 超时（B1B2 halt signatures 1）、r3 55/60 达判据，三结果均记；o177 17/17。**①确认实捕累计 49 例**（本阶段 +2），挂账不变。判据未改。
**演示**：demo-s181.mp4 235903B、69 秒真屏实录（帧核验桌面 640x480/3976 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第七十七步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §211 阶段一百八十二：P7 第七十七步 l3cache-face、feat1d-face、mcgcap-msr（督查发令自动衔接）
### §211.0 预登记（落盘后不事后改）
**背景**：s181prod 基线（EFI 539e5bd069513b44），fix29 定版，①确认实捕累计 49 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失、18822 通、geph5 active、无 QEMU 残留、检查点本地补同步后两端 sha 一致 61a35b671d84e082、宿主 i5-9500T flags 含 mce/mca/msr/apic/sse2/clflush）：xen-platform 需 Xen guest 本批不选（如实记）；KVM 掩盖的频率/TSC 比率叶（leaf 0x15/0x16，s179 已证伪）不重复选；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：L3-cache face（CPUID leaf4 sub3 type/level/line，s177 sub0 data、s180 sub1 instruction、s181 sub2 L2）；leaf1-EDX face（CPUID leaf1 EDX FPU/TSC/MSR/APIC/SSE/SSE2，s181 只覆盖同叶 ECX）；mcgcap MSR face（IA32_MCG_CAP MSR 0x179 bank count/CTL_P，源码无 MCG 覆盖）。本批选 l3cache-face（三级缓存面）+feat1d-face（leaf1 EDX 特性面）+mcgcap-msr（机器检查能力 MSR 面）。
**假设（待证伪）**：①l3cache-face：max>=4，leaf4 sub3 EAX[4:0] 类型=3（unified）且 EAX[7:5] 层级=3，EBX[11:0]+1 行大小>=16，[L3CACHE-FACE] PASS（ways/sets 照打印）；不符静默。仅 cpuid 读。②feat1d-face：max>=1，leaf1 EDX FPU(bit0)/TSC(bit4)/MSR(bit5)/APIC(bit9)/SSE(bit25)/SSE2(bit26) 至少四位，[FEAT1D-FACE] PASS（edx 照打印）；不符静默。仅 cpuid 读。③mcgcap-msr：max>=1 且 leaf1 EDX MCA(bit14) 门控（仪器 CPU 特性门控审计），rdmsr 0x179 bank count（bits7:0）>=1，[MCGCAP-MSR] PASS（v/ctl_p bit8 照打印）；不支持/不符静默。仅 rdmsr 未写 MSR。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①l3cache_face.h/c（纯函数：max/type/level/line 判定）②feat1d_face.h/c（纯函数：max/特性位计数判定）③mcgcap_msr.h/c（纯函数：门控/count/ctl_p 判定）④patch_s182_kernel 接线+build.py files ⑤宿主单测 test_s182_host。
**判据**：宿主单测全过；KVM rig qemu_s182_test（boot1: q35，L3CACHE-FACE PASS+FEAT1D-FACE PASS+MCGCAP-MSR PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s182prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 L3 缓存/真 leaf1 EDX 特性/真机器检查硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s182prod→KVM rig→门禁→演示 demo-s182.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s182/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §211.1 裁决（2026-12-26 收官）
**达成**：宿主单测 6/6（本地＋备用机双跑）；KVM rig 11/11 首跑即通（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s182prod EFI 62dc80cdaddb6bb2（7,967,744B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s182/（25 文件，含 o215 r1/r2 串口与 demo-serial）。连接注记：ControlMaster socket 缺失，本阶段 18822 直连（自建复用主连接）；侦察时备用机检查点缺 §210.1 裁决，已补同步后两端一致。
- l3cache-face（leaf4 sub3 L3 缓存）：type=00000003 level=00000003 line=00000040 ways=00000010 sets=00004000 PASS（rig+demo）。仅 cpuid 读。
- feat1d-face（leaf1 EDX）：edx=1F8BFBFF fpu=1 tsc=1 msr=1 apic=1 sse=1 sse2=1 PASS（rig+demo）。仅 cpuid 读。
- mcgcap-msr（IA32_MCG_CAP）：v=000000000900010A count=0000000A ctl_p=00000001 PASS（rig+demo，CPUID leaf1 EDX MCA 门控）。仅 rdmsr 未写 MSR。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 r1 boot3 B4/B5 停滞后 rc=124 超时无 RESULT（①浏览器/TCP 停滞签名）、r2 59/60 达判据，双结果均记；o177 17/17。**①确认实捕累计 50 例**（本阶段 +1），挂账不变。判据未改。
**演示**：demo-s182.mp4 236725B、70.5 秒真屏实录（帧核验桌面 640x480/3960 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第七十八步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §212 阶段一百八十三：P7 第七十八步 mcgstatus-msr、tscdeadline-msr、tscaux-msr（督查发令自动衔接）
### §212.0 预登记（落盘后不事后改）
**背景**：s182prod 基线（EFI 62dc80cdaddb6bb2），fix29 定版，①确认实捕累计 50 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失、18822 通、geph5 active、无 QEMU 残留、检查点两端 sha 一致 30e81c3c5bba6857、宿主 i5-9500T flags 含 mce/mca/msr/sep/pat）：xen-platform 需 Xen guest 本批不选（如实记）；KVM 掩盖的频率/TSC 比率叶（leaf 0x15/0x16，s179 已证伪）不重复选；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：mcg-status MSR face（IA32_MCG_STATUS MSR 0x17A，s182 只覆盖 MCG_CAP 0x179）；tsc-deadline MSR face（IA32_TSC_DEADLINE MSR 0x6E0，源码无覆盖）；tsc-aux MSR face（IA32_TSC_AUX MSR 0xC0000103，sched 内部写 CPU 序号、认领面未覆盖，同 s170 tsc_face 先例）。本批选 mcgstatus-msr（机器检查状态 MSR 面）+tscdeadline-msr（TSC 截止定时器 MSR 面）+tscaux-msr（TSC 辅助 MSR 面）。
**假设（待证伪）**：①mcgstatus-msr：max>=1 且 leaf1 EDX MCA(bit14) 门控（仪器 CPU 特性门控审计，s182 rig 已证 guest 该位=1），rdmsr 0x17A 成功读回（值照打印、MCIP bit2/RIPV bit0/EIPV bit1 照打印），[MCGSTATUS-MSR] PASS；不支持静默。仅 rdmsr 未写 MSR。②tscdeadline-msr：max>=1 且 leaf1 ECX TSC-deadline(bit24) 门控（s181 rig 已证 guest ECX=F7FAB223 该位=1），rdmsr 0x6E0 成功读回（值照打印），[TSCDEADLINE-MSR] PASS；不支持静默。仅 rdmsr 未写 MSR。③tscaux-msr：max_ext>=0x80000001 且 leaf 0x80000001 EDX RDTSCP(bit27) 门控（s176 rig 已证 rdtscp=1），rdmsr 0xC0000103 值<64（per-CPU 序号，MAXCPU 8），[TSCAUX-MSR] PASS（值照打印）；不支持/不符静默。仅 rdmsr 未写 MSR。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①mcgstatus_msr.h/c（纯函数：门控/MCIP/RIPV/EIPV 判定）②tscdeadline_msr.h/c（纯函数：门控/值判定）③tscaux_msr.h/c（纯函数：门控/序号范围判定）④patch_s183_kernel 接线+build.py files ⑤宿主单测 test_s183_host。
**判据**：宿主单测全过；KVM rig qemu_s183_test（boot1: q35，MCGSTATUS-MSR PASS+TSCDEADLINE-MSR PASS+TSCAUX-MSR PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s183prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真机器检查状态/真 TSC 截止定时器/真 TSC_AUX 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s183prod→KVM rig→门禁→演示 demo-s183.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s183/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §212.1 裁决（2026-12-26 收官）
**达成**：宿主单测 6/6（本地＋备用机双跑）；KVM rig 11/11 首跑即通（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s183prod EFI 928a7aa645c1e4d6（7,968,768B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s183/（25 文件，含 o215 r1/r2 串口与 demo-serial）。连接注记：ControlMaster socket 缺失，本阶段 18822 直连（自建复用主连接）。
- mcgstatus-msr（IA32_MCG_STATUS）：v=0000000000000000 mcip=0 ripv=0 eipv=0 PASS（rig+demo，CPUID leaf1 EDX MCA 门控）。仅 rdmsr 未写 MSR。
- tscdeadline-msr（IA32_TSC_DEADLINE）：v=0000000000000000 armed=0 PASS（rig+demo，CPUID leaf1 ECX TSC-deadline 门控）。仅 rdmsr 未写 MSR。
- tscaux-msr（IA32_TSC_AUX）：v=0000000000000000 PASS（rig+demo，CPUID leaf 0x80000001 EDX RDTSCP 门控）。仅 rdmsr 未写 MSR。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 r1 boot4 浏览器/TCP 停滞后 rc=124 超时无 RESULT（①签名，heartbeat 推进）、r2 58/60 达判据，双结果均记；o177 17/17。**①确认实捕累计 51 例**（本阶段 +1），挂账不变。判据未改。
**演示**：demo-s183.mp4 220853B、70 秒真屏实录（帧核验桌面 640x480/3996 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第七十九步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §213 阶段一百八十四：P7 第七十九步 mcgctl-msr、sysenter-msr、fsgsbase-msr（督查发令自动衔接）
### §213.0 预登记（落盘后不事后改）
**背景**：s183prod 基线（EFI 928a7aa645c1e4d6），fix29 定版，①确认实捕累计 51 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失、18822 通、geph5 active、无 QEMU 残留、检查点两端 sha 一致 d01a1bbe1ceff974、宿主 i5-9500T flags 含 mce/mca/msr/sep/pat）：xen-platform 需 Xen guest 本批不选（如实记）；KVM 掩盖的频率/TSC 比率叶（leaf 0x15/0x16，s179 已证伪）不重复选；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：mcg-ctl MSR face（IA32_MCG_CTL MSR 0x17B，s182 MCG_CAP ctl_p=1、s183 只覆盖 MCG_STATUS 0x17A）；sysenter MSR face（IA32_SYSENTER_CS/ESP/EIP MSR 0x174/0x175/0x176，源码无覆盖）；fsgs-base MSR face（IA32_FS_BASE/GS_BASE MSR 0xC0000100/0xC0000101，s183 只覆盖 TSC_AUX 0xC0000103）。本批选 mcgctl-msr（机器检查控制 MSR 面）+sysenter-msr（SYSENTER 入口 MSR 面）+fsgsbase-msr（FS/GS 基址 MSR 面）。
**假设（待证伪）**：①mcgctl-msr：max>=1 且 leaf1 EDX MCA(bit14) 门控（仪器 CPU 特性门控审计，s182/s183 rig 已证 guest 该位=1），rdmsr 0x17B 成功读回（值照打印、bit0 照打印），[MCGCTL-MSR] PASS；不支持静默。仅 rdmsr 未写 MSR。②sysenter-msr：max>=1 且 leaf1 EDX SEP(bit11) 门控（s182 rig 已证 guest EDX=1F8BFBFF 该位=1），rdmsr 0x174/0x175/0x176 成功读回（cs/esp/eip 照打印），[SYSENTER-MSR] PASS；不支持静默。仅 rdmsr 未写 MSR。③fsgsbase-msr：max_ext>=0x80000001 且 leaf 0x80000001 EDX SYSCALL(bit11) 门控（s176 rig 已证 guest EDX=2C100800 该位=1），rdmsr 0xC0000100/0xC0000101 成功读回（fs/gs 照打印），[FSGSBASE-MSR] PASS；不支持静默。仅 rdmsr 未写 MSR。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①mcgctl_msr.h/c（纯函数：门控/bit0 判定）②sysenter_msr.h/c（纯函数：门控/cs 判定）③fsgsbase_msr.h/c（纯函数：门控/基址判定）④patch_s184_kernel 接线+build.py files ⑤宿主单测 test_s184_host。
**判据**：宿主单测全过；KVM rig qemu_s184_test（boot1: q35，MCGCTL-MSR PASS+SYSENTER-MSR PASS+FSGSBASE-MSR PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s184prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真机器检查控制/真 SYSENTER/真 FS/GS 基址硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s184prod→KVM rig→门禁→演示 demo-s184.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s184/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §213.1 裁决（2026-12-26 收官）
**达成**：宿主单测 6/6（本地＋备用机双跑）；KVM rig 11/11 首跑即通（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s184prod EFI 72cac055e98eee52（7,970,304B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s184/（24 文件，含 o153 run1 diag0/run1b 与 demo-serial）。连接注记：ControlMaster socket 缺失，本阶段 18822 直连（自建复用主连接）。
- mcgctl-msr（IA32_MCG_CTL）：v=FFFFFFFFFFFFFFFF bit0=1 PASS（rig+demo，CPUID leaf1 EDX MCA 门控）。仅 rdmsr 未写 MSR。
- sysenter-msr（IA32_SYSENTER_CS/ESP/EIP）：cs=0 esp=0 eip=0 PASS（rig+demo，CPUID leaf1 EDX SEP 门控）。仅 rdmsr 未写 MSR。
- fsgsbase-msr（IA32_FS_BASE/GS_BASE）：fs=0 gs=0 PASS（rig+demo，CPUID 0x80000001 EDX SYSCALL 门控）。仅 rdmsr 未写 MSR。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 run1 harness monitor socket 缺失 rc=1（diag0 存档）复跑 run1b 3/3、run2/run3 各 3/3，双结果均记；o215 57/60 达判据；o177 17/17。**①未现身，确认实捕累计仍 51 例**，挂账不变。判据未改。
**演示**：demo-s184.mp4 242953B、71 秒真屏实录（帧核验桌面 640x480/4015 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第八十步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §214 阶段一百八十五：P7 第八十步 kernelgs-msr、mtrrdef-msr、tsc-msr（督查发令自动衔接）
### §214.0 预登记（落盘后不事后改）
**背景**：s184prod 基线（EFI 72cac055e98eee52），fix29 定版，①确认实捕累计 51 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失、18822 通、geph5 active、无 QEMU 残留、检查点补同步后两端 sha 一致 12248004dd570d6b、宿主 i5-9500T flags 含 msr/sep/mtrr/mca/pat）：xen-platform 需 Xen guest 本批不选（如实记）；KVM 掩盖的频率/TSC 比率叶（leaf 0x15/0x16，s179 已证伪）不重复选；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：kernel-gs MSR face（IA32_KERNEL_GS_BASE MSR 0xC0000102，s184 只覆盖 FS/GS_BASE 0xC0000100/101、s183 TSC_AUX 0xC0000103）；mtrr-def MSR face（IA32_MTRR_DEF_TYPE MSR 0x2FF，s169 mtrr_pat 只覆盖 MTRRCAP/PAT）；tsc MSR face（IA32_TIME_STAMP_COUNTER MSR 0x10，s170 tsc_face 只 rdtsc 未读 MSR）。本批选 kernelgs-msr（内核 GS 基址 MSR 面）+mtrrdef-msr（MTRR 缺省类型 MSR 面）+tsc-msr（时间戳计数器 MSR 面）。
**假设（待证伪）**：①kernelgs-msr：max_ext>=0x80000001 且 leaf 0x80000001 EDX SYSCALL(bit11) 门控（仪器 CPU 特性门控审计，s176/s184 rig 已证 guest 该位=1），rdmsr 0xC0000102 成功读回且基址 canonical（>>48==0，值照打印），[KERNELGS-MSR] PASS；不支持/不符静默。仅 rdmsr 未写 MSR。②mtrrdef-msr：max>=1 且 leaf1 EDX MTRR(bit12) 门控（s182 rig 已证 guest EDX=1F8BFBFF 该位=1），rdmsr 0x2FF 保留位清零（>>12==0，type/E/FE 照打印），[MTRRDEF-MSR] PASS；不支持/不符静默。仅 rdmsr 未写 MSR。③tsc-msr：max>=1 且 leaf1 EDX TSC(bit4) 门控（s182 rig 已证该位=1），rdmsr 0x10 两读推进（v2>v1，值照打印），[TSC-MSR] PASS；不支持/不符静默。仅 rdmsr 未写 MSR。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①kernelgs_msr.h/c（纯函数：门控/canonical 判定）②mtrrdef_msr.h/c（纯函数：门控/保留位判定）③tsc_msr.h/c（纯函数：门控/推进判定）④patch_s185_kernel 接线+build.py files ⑤宿主单测 test_s185_host。
**判据**：宿主单测全过；KVM rig qemu_s185_test（boot1: q35，KERNELGS-MSR PASS+MTRRDEF-MSR PASS+TSC-MSR PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s185prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 KERNEL_GS_BASE/真 MTRR 缺省类型/真 TSC MSR 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s185prod→KVM rig→门禁→演示 demo-s185.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s185/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §214.1 裁决（2026-12-26 收官）
**达成**：宿主单测 6/6（本地＋备用机双跑）；KVM rig 11/11（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS；首发 rig 匹配串 transform 残留 cs=/fs= 致 8/11、rig-diag1 存档，修匹配串后重跑 11/11，三驱动首发串口即全 PASS）；s185prod EFI e5a2ade3a732e565（7,972,352B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s185/（22 文件，含 rig-diag1 与 demo-serial）。连接注记：ControlMaster socket 缺失，本阶段 18822 直连（自建复用主连接）；侦察时备用机检查点缺 §213.1 裁决，已补同步后两端一致。
- kernelgs-msr（IA32_KERNEL_GS_BASE）：v=0000000000000000 PASS（rig+demo，CPUID 0x80000001 EDX SYSCALL 门控）。仅 rdmsr 未写 MSR。
- mtrrdef-msr（IA32_MTRR_DEF_TYPE）：v=0000000000000C06 type=00000006 e=00000001 fe=00000001 PASS（rig+demo，CPUID leaf1 EDX MTRR 门控）。仅 rdmsr 未写 MSR。
- tsc-msr（IA32_TIME_STAMP_COUNTER）：v=0000000A6E231AA0 PASS（rig+demo，CPUID leaf1 EDX TSC 门控，两读推进）。仅 rdmsr 未写 MSR。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 59/60 达判据（首跑）；o177 17/17。**①未现身，确认实捕累计仍 51 例**，挂账不变。判据未改。
**演示**：demo-s185.mp4 242395B、71.5 秒真屏实录（帧核验桌面 640x480/4070 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第八十一步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。
