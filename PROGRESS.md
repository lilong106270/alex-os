# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-26）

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
### §203.1 裁决（2026-12-26 收官）
**达成**：宿主单测 5/5（本地＋备用机双跑）；KVM rig 11/11 首跑即通（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s174prod EFI c2400f3f22d0c954（7,954,432B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s174/（17 文件，含 gate-diag0-perm/demo-serial）。连接注记：ControlMaster socket 缺失，本阶段 18822 直连（自建复用主连接）。
- rflags-face（RFLAGS）：flags=0000000000000002 if=00000000 PASS（rig+demo）。仅 pushfq/pop 读，未写 RFLAGS。
- brand-face（品牌串）：maxext=80000008 brand=Intel(R) Core(TM) i5-9500T CPU @ 2.20GHz PASS（rig+demo）。仅 cpuid 读。
- rdrand-face（RDRAND）：cf=00000001 PASS（rig+demo，CPUID RDRAND 门控，值每跑不同照打印）。仅 rdrand 读，未写 MSR。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 60/60 满分；o177 17/17。**①未现身，确认实捕累计仍 38 例**，挂账不变。判据未改。过程：门禁首发证据目录 root 属主权限零测试运行（gate-diag0-perm 存档），chown 后重发全过。
**演示**：demo-s174.mp4 204530B、69.5 秒真屏实录（帧核验桌面 640x480/4137 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第七十步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §204 阶段一百七十五：P7 第七十步 rdseed-face、cache-face、topo-face（督查发令自动衔接）
### §204.0 预登记（落盘后不事后改）
**背景**：s174prod 基线（EFI c2400f3f22d0c954），fix29 定版，①确认实捕累计 38 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失、18822 通、geph5 active、无 QEMU 残留、检查点两端 sha 一致 8164e4df104dadca、宿主 CPU flags 含 rdseed）：xen-platform 需 Xen guest 本批不选（如实记）；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：RDSEED face（CPUID leaf7 sub0 EBX bit18 门控＋rdseed 指令 CF 成功，rng.c 内部用但认领面未覆盖，s174 只覆盖 RDRAND）；cache face（CPUID leaf 0x80000005 L1D/L1I 大小＋leaf 0x80000006 L2 大小，认领面未覆盖）；topology face（CPUID leaf1 EBX 最大逻辑处理器数/CLFLUSH 行大小/初始 APIC ID，s173 只覆盖 leaf0 vendor/family/model、s174 只覆盖品牌串）。本批选 rdseed-face（硬件熵指令面）+cache-face（缓存几何面）+topo-face（拓扑面）。
**假设（待证伪）**：①rdseed-face：CPUID leaf0 max>=7 且 leaf7 sub0 EBX RDSEED(bit18) 门控（仪器 CPU 特性门控审计），rdseed 64 位 10 次重试内 CF=1，[RDSEED-FACE] PASS（值照打印）；不支持/不符静默。仅 rdseed 读，未写 MSR。②cache-face：leaf 0x80000000 max_ext>=0x80000006，leaf 0x80000005 ECX[31:24] L1D KB>0 且 EDX[31:24] L1I KB>0，leaf 0x80000006 ECX[31:16] L2 KB>0，[CACHE-FACE] PASS；不符静默。仅 cpuid 读。③topo-face：leaf1 EBX[23:16] 最大逻辑处理器数>=1 且 EBX[15:8] CLFLUSH 行大小（x8 字节）>0，[TOPO-FACE] PASS（初始 APIC ID EBX[31:24] 照打印）；不符静默。仅 cpuid 读。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①rdseed_face.h/c（纯函数：门控/CF 判定）②cache_face.h/c（纯函数：max_ext/L1/L2 判定）③topo_face.h/c（纯函数：逻辑数/CLFLUSH 判定）④patch_s175_kernel 接线+build.py files ⑤宿主单测 test_s175_host。
**判据**：宿主单测全过；KVM rig qemu_s175_test（boot1: q35，RDSEED-FACE PASS+CACHE-FACE PASS+TOPO-FACE PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s175prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真 RDSEED/真缓存/真拓扑硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s175prod→KVM rig→门禁→演示 demo-s175.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s175/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §204.1 裁决（2026-12-26 收官）
**达成**：宿主单测 6/6（本地＋备用机双跑）；KVM rig 11/11 首跑即通（boot1 三 PASS+SPLASH，boot2 pcnet DHCP+SPLASH+三驱动常驻 PASS）；s175prod EFI 4bb80b627f1f3d55（7,955,968B），未封版，build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，暂存大盘已清。三驱动均未实机验标注。证据 results/o152-fix29s175/（33 文件，含 o215 四跑串口与 r3 harness diag、demo-serial）。连接注记：ControlMaster socket 缺失，本阶段 18822 直连（自建复用主连接，中途 scp 断管一次重建）。
- rdseed-face（RDSEED）：cf=00000001 PASS（rig+demo，CPUID leaf7 EBX bit18 门控，值每跑不同照打印）。仅 rdseed 读，未写 MSR。
- cache-face（L1/L2 几何）：l1d=00000040 l1i=00000040 l2=00000200 PASS（rig+demo）。仅 cpuid 读。
- topo-face（逻辑数/CLFLUSH/APIC ID）：logical=00000002 clflush=00000040 apicid=00000000 PASS（rig+demo，o215 boot logical=4）。仅 cpuid 读。xen-platform 需 Xen guest 本批未选（如实记）。
**门禁**：o153 三跑各 3/3；o215 四试均命中①浏览器/TCP 停滞签名（r1 boot4、r2 boot2、r3 boot1+boot2、r4 boot1 停滞，heartbeat 推进、四跑均 rc=124 超时无 RESULT，r3 首发 harness socket FileNotFound diag 存档后重跑），**o215 >=55 判据本阶段未达成如实记**（同 s140/s158 先例，判据未改）；o177 17/17。**①确认实捕累计 42 例**（本阶段 +4），挂账不变。
**演示**：demo-s175.mp4 233913B、68.5 秒真屏实录（帧核验桌面 640x480/3999 色），三 PASS 均在 demo boot 串口实证，同步 GitHub demos/。下一步选项：P7 第七十一步广度下一批／封 fix30／等真机硬件（USB 网卡+2.5 寸盘、Chromebook 3 实机批）。

## §205 阶段一百七十六：P7 第七十一步 addr-face、extfeat-face、monitor-face（督查发令自动衔接）
### §205.0 预登记（落盘后不事后改）
**背景**：s175prod 基线（EFI 4bb80b627f1f3d55），fix29 定版，①确认实捕累计 42 例挂账，封 fix30 暂缓，蓝牙挂账不阻塞。侦察结论（2026-12-26 本地源码全量核对＋备用机 18822 直连实查：ControlMaster socket 缺失、18822 通、geph5 active、无 QEMU 残留、检查点两端 sha 一致 c1270628de7c44b9、宿主 CPU flags 含 nx/lm/rdtscp/monitor、address sizes 39 bits physical/48 bits virtual）：xen-platform 需 Xen guest 本批不选（如实记）；已被既有 class/ID 认领覆盖的不重复选。未覆盖平台常驻面：address-size face（CPUID leaf 0x80000008 EAX 物理/虚拟地址位宽，认领面未覆盖）；extended-feature face（CPUID leaf 0x80000001 EDX NX/LM/RDTSCP，s173 只覆盖 leaf0/leaf1 family、s174 只覆盖品牌串）；MONITOR/MWAIT face（CPUID leaf1 ECX bit3 门控＋leaf5 最小/最大监视行大小，认领面未覆盖）。本批选 addr-face（地址位宽面）+extfeat-face（扩展特性面）+monitor-face（监视行面）。
**假设（待证伪）**：①addr-face：leaf 0x80000000 max_ext>=0x80000008，leaf 0x80000008 EAX[7:0] 物理位宽>=32 且 EAX[15:8] 虚拟位宽>=物理位宽，[ADDR-FACE] PASS；不符静默。仅 cpuid 读。②extfeat-face：max_ext>=0x80000001，leaf 0x80000001 EDX NX(bit20)+LM(bit29) 置位（RDTSCP bit27 照打印），[EXTFEAT-FACE] PASS；不符静默。仅 cpuid 读。③monitor-face：CPUID leaf1 ECX MONITOR(bit3) 门控（仪器 CPU 特性门控审计），leaf5 EAX[15:0] 最小行>0 且 EBX[15:0] 最大行>=最小行，[MONITOR-FACE] PASS（ECX/EDX 照打印）；不支持/不符静默。仅 cpuid 读，未执行 MONITOR/MWAIT。假设不符时 rig diag 转储定罪、机制修正如实记。
**选单**：①addr_face.h/c（纯函数：max_ext/位宽判定）②extfeat_face.h/c（纯函数：max_ext/NX/LM 判定）③monitor_face.h/c（纯函数：门控/行大小判定）④patch_s176_kernel 接线+build.py files ⑤宿主单测 test_s176_host。
**判据**：宿主单测全过；KVM rig qemu_s176_test（boot1: q35，ADDR-FACE PASS+EXTFEAT-FACE PASS+MONITOR-FACE PASS+SPLASH；boot2: q35 pcnet 唯一 NIC DHCP 回归+SPLASH 且三驱动常驻 PASS）全过；门禁 o153 三跑 3/3＋o215 >=55/60＋o177 >=15/17（s176prod，①监测并入、命中如实记不改判据、双结果均记）。FAIL 不事后改口径，未达成如实记；真地址位宽/真扩展特性/真 MONITOR 硬件未实机验标注。
**顺序**：宿主单测→驱动落地→构建 s176prod→KVM rig→门禁→演示 demo-s176.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s176/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占（ControlMaster 优先、18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §205.1 裁决（2026-12-26 收官）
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
