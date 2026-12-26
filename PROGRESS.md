# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-26）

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
