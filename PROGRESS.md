# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-05）

|---|---|---|---|---|
| 7 | 0x2D1EC6D9 | 0x1401E06D9 | smp_cpu_index+0x9（smp.obj） | 返回地址（其前 call → sched_cpu_tscaux_ok） |
| 8 | 0x340003F800000020 | — | — | 打包数据（非指针） |
| 9 | 0x2D00D3E8 | 0x1400013E8 | serial_putc_raw+0x68（serial.obj） | 返回地址（前 call → outb） |
| 11 | 0xC000010000004031 | — | — | 打包数据（低半 in 值 0x4031） |
| 12 | 0x408138 | — | — | 非指针数据（与 idx18 同值、48B 间距；低 16 位 0x8138 即最终 #GP err 码，与毒化 CS 槽互证） |
| 13 | 0x2D080568 | 0x140074568 | lx_set_fs+0x18（lx.obj） | 返回地址（前 call → lx_wrmsr） |
| 14 | 0xAE1505DC | — | — | 非指针数据（in 值 0xFEE00300＝LAPIC 基址；逐事件可变） |
| 15 | 0x2D0941B9 | 0x1400881B9 | apic_id+0x9（apic.obj） | 返回地址（本槽原为 vec 槽，in=0x31） |
| 17 | 0x0000000400000000 | — | — | rip 槽毒化值（in＝send_ipi+0x3f） |
| 18 | 0x408138 | — | — | cs 槽毒化值（in＝0x8） |
| 19 | 0x2D0AD9F3 | 0x1400A19F3 | lx_switch_fs+0xF3（process.obj） | 返回地址（前 call → lx_set_fs） |
| 20 | 6 | — | — | rsp 槽毒化值（in＝f+0xB0） |
| 21 | 0x2D0941B9 | 0x1400881B9 | apic_id+0x9（apic.obj） | 返回地址（ss 槽，in＝0x10） |

**§29.4 笔误更正**：其 idx19 的 VMA 写成 0x14009D9F3（→sched_common+0x2FB3）系换算错误；正确换算是 0x1400A19F3 → lx_switch_fs+0xF3（lx_switch_fs 基址 0x1400A1900，hunt23 map 实证）。四个原「未解析」VMA 至此全解：0x1401E06D9→smp_cpu_index+0x9、0x1400013E8→serial_putc_raw+0x68、0x140074568→lx_set_fs+0x18、0x14009D9F3→（笔误值，真值 0x1400A19F3）lx_switch_fs+0xF3。覆写镜像的调用链内容由此完整：**lx_switch_fs→lx_set_fs（+lx_wrmsr）、send_ipi 侧 smp_cpu_index/apic_id、serial_putc_raw**——即调度切换＋IPI 发送＋串口打印三条 C 链的返回地址混合体。

### 30.2 第 24 阶段仪器（patch_o152hunt24.py，仅 sched.c，叠 hunt23 链＋IST 在位）

1. **dbw2_all**：第二条广播监视通道（IPI 向量 0x34、DR2），in 快照时在全 CPU 武装受害帧 **rip 槽（f+136）**（本 CPU 直接武装、余者广播）；DR2 编码 F24_DR2_BITS=0x9000010（L2＋R/W2=write＋LEN2=8B，与 F17_DR2_BITS 同值同义）；dbwatch_dispatch 对 B2 命中先按 DR2 当前地址判别：F24 地址→src|=256 并环记，否则落回 F17 slot A 分类。已知干扰（接受）：E4 钩子在本 CPU 窗口中途把 DR2 改指 F17 slot A，rip 槽覆盖仅 E4 前有效；ss 槽（DR0 本地＋DR1 广播）全窗覆盖，为本阶段主通道。
2. **F24DBW 环**：每次 dbwatch_dispatch 命中无条件环记（cpu/src/dr6/rip/rsp，原子 head，64 项），mid 与 disarm 两处转储——修 §29.1 的 val= 撕裂证据债。首版转储未过滤，val boot1 实测 [F24DBW] 238,021 行（全局环被 F17 类命中持续推进、每周期 dump 12 行成洪水，串口 23.6MB）；已改过滤版（只印 src 带 1|2|256 位者、余计 skip=），复跑 boot 串口回落至 ~47KB。
3. **F24OTH**：arm 时快照全 CPU f19_head，mid 转储其他 CPU 窗内新增环条目。
4. **F24CTX**：arm 时快照帧下 8 词（LO）与帧上 8 词（HI），mid 印变化项，定扫宽。
5. **val 正对照**（patch_o152hunt24val.py 武装）：首次 arm 时对 rip 槽同值回存（期望 B2/src 256）＋ss 槽同值回存（期望 B0/src 2），两者入环才印 [F24TEST] pass。

构建：BOOTX64.EFI.hunt24ver＝44fa6523ec85503a（6,804,480 B）；BOOTX64.EFI.hunt24vale4＝963b7ec304a47f63；两构建 map 均经 relink 身份校验（BOOTX64.map.o152hunt24 / .o152hunt24val，header-masked 哈希逐字相同）。

### 30.3 正对照结果（仪器可信）

- [F24TEST] pass ×2：val 首跑 boot1（me=3，got256=1 got2=1）、val 复跑 boot2（me=2，got256=1 got2=1）——DR2 rip 槽通道与 DR0 ss 槽通道均能命名 store 写者且 rip 归因正确（复跑 boot2 的两条命中经 val map 解析＝f24_selftest+0x5a／+0x84，即对照自身）。
- [DBTEST] pass：val、ver 两构建的 boot 均见；[F23TEST] p1pass p2pass（val boot2）。store 监视链整体可信（与第 15 阶段 DR1 掩码修正后的口径一致）。

### 30.4 两例新 FRM17 事件（几何与 r3-boot2 同构）

| | val r1-boot2 | ver r1-boot3 |
|---|---|---|
| EFI | hunt24vale4 | hunt24ver |
| me / f | 2 / 0x4D29980 | 1 / 0x48BCA10 |
| n（被改词数） | 13（0x0D） | 6 |
| inrsp / live | 0x4D29A30（＝f+0xB0）/ 0x4D295D0 | 0x48BCAC0（＝f+0xB0）/ 0x48BC660 |
| inseq==midseq | （同构，DIFF 同窗） | 1 == 1 ✔ |
| 结局 | halt（#GP rip 0x2D369761） | halt（#GP rip 0x2D369761） |
| F24DBW | rel=2（均为对照自身命中） | **rel=0 skip=32** |
| F24CTX | hi4/hi6/hi7 变化 | hi1/hi4/hi5/hi6/hi7 变化（扫宽越过帧顶） |

val boot2 被改词（base=0x2D00A000）：idx7＝0x1401E0BB9（val map: bot+0xb9，usb_msc）、idx9＝serial_putc_raw+0x68、idx13＝lx_set_fs+0x18、idx15/21＝apic_id+0x9、idx19＝lx_switch_fs+0xF3（val map）、idx17/18/20 与 r3 同型。ver boot3 被改词 {13,14,15,19,20,21}：idx13＝0x2D1EB5B9（与 val idx7 同值；ver map: bot+0xb9）、idx15＝serial_putc_raw+0x68、idx19＝0x1000000000、idx20＝0xCAD53F44、idx21＝apic_id+0x9。**三例事件（含 r3-boot2）的共同核**：serial_putc_raw+0x68、apic_id+0x9（ss 槽）、lx 切换链返回地址、打包数据词、inrsp＝f+0xB0。

ver r1-boot1 另有一例**异签名 halt**（vec 0x0D rip=0x2D1EB6EA cr2=0xE7 fa=0x4F969E0，无 DIFF/FRM17），非本阶段猎物（姐妹族签名），串口已单独存档（o215-hunt24ver-r1-boot1-serial-halt-other.log），不在此裁决。

### 30.5 决定性负证据：store 通道全静默（ver r1-boot3）

ver 构建无对照自耗：事件窗内 cpu1 的 DR0 全程武装于 f+168（dbw_arm 于 in 块无条件执行；同构建 boot 的 [DBTEST] pass 实证通道活着），DR1 广播在 cpu2/cpu3 实证武装（[DBWALL] me=1 addr=0x48BCAB8＝f+168，c2=1/1、c3=1/1；cpu0 armed=0 仅该 CPU 覆盖缺失，不影响结论方向——写者若在 cpu0，其 store 仍会撞 cpu1 的 DR0？否：DR0 只监视本 CPU 的 store；cpu0 的 store 由其 DR1 覆盖，而 cpu0 未武装。故严格结论＝cpu1/cpu2/cpu3 的 store 被排除，cpu0 的 store 未被本例覆盖；但 F24OTH 显示 cpu0 窗内仅有其自身帧 0x48BCED0 的桩/派发记录与 idle 上下文记录，无指向受害帧的活动，且三例事件的受害 CPU 均为窗主 CPU 本人（me=2,2,1），写者与窗同 CPU 的先验最强）。**在写者＝窗主 CPU（cpu1）的前提下：DR0 全窗武装而 rel=0，即毒化窗内没有任何数据 store 写过 ss 槽（f+168）与 rip 槽（f+136，E4 改指前）**。§29.5 候选 (b) 的值模式/store 监视就此给出阴性裁决：**「覆写镜像由 C 代码以普通 store 写入帧槽」一说证伪**。镜像中的 C 返回地址不是 store 拷贝的产物，而是**同栈嵌套调用自身的栈活动残渣**——§22 定案的同栈嵌套投递帧重叠机制，其嵌套处理链的 C 帧（lx_switch_fs 链、send_ipi 链、serial 链）恰好回填了被 §29 读作「C 栈镜像」的那些槽位；§29 的观察无误，归因（store 覆写）有误，本阶段予以更正。

### 30.6 裁决与缺陷点

**第 24 阶段收官（按收官条件第二支：值模式监视证伪 C 栈覆写说；第一支的调用链内容与 rsp 覆盖原因亦已大部回答）**：

1. 残腿写者不是某条 C 调用链的 store，而是一个**在受害帧所在栈上嵌套发生的投递＋处理链整体**：其硬件帧推送与 C 调用压栈自受害帧的 rsp 边界（inrsp＝f+0xB0，三例全同）向下生长，穿过停泊帧的槽区，留下以 lx_switch_fs→lx_set_fs、send_ipi→smp_cpu_index→apic_id、serial_putc_raw 为骨架的返回地址残渣，并最终以毒化后的 iretq 帧交付 #GP（rip 0x2D369761 族＝isr_epilogue iretq 本身）。
2. **调度器帧停泊模型的具体缺陷点**：IPI31 帧被停泊/交付在**活 C 栈的活动顶边**（帧 rsp 恰＝帧顶 f+0xB0、帧体紧贴栈的当前生长前沿）。停泊模型默认帧上方区域惰性、帧体在消费前不被触碰；但该区域正是同一栈上任何嵌套投递（IPI31 自身或其他向量）构建其帧与 C 栈的起点——嵌套一旦在窗内发生，其栈活动必然自顶边向下扫过停泊帧槽。守卫 (b) 只封 sched_common 的 C 级重入，封不住投递层在同栈的帧构建与处理链压栈。此即第 22 阶段「投递重叠」在帧停泊语境下的完整形态，也是残腿与 #DB 家族同源的最终解释。
3. 未钉死（明记，不冒充）：(i) 携带 lx_switch_fs 链的具体嵌套向量（候选：嵌套 IPI31 在守卫检查前的桩/派发段、或同栈上的 LX 派发）；(ii) idx17＝0x400000000、idx18＝0x408138 的逐词来源；(iii) cpu0 在 ver 事件中 DR1 未武装的覆盖缺口（后续若再取证须先修此缺口）。三项均不改变定性，且防御性修复（IST 式隔离＋帧停泊避开活栈顶边）不依赖其答案——修复阶段按既定路线（fix28：异常 IST 已验，另加停泊帧与活栈顶边隔离）推进，绿了再封版；守卫 (b) 在修复落地前绝不撤。
4. 证据存档：results/o152-hunt24val/o215-hunt24val-r1-boot1-serial-f24test-pass.log（对照 pass 首证，24.5MB 洪水版）、o215-hunt24val-r1-boot2-serial-F24HIT.log；results/o152-hunt24ver/o215-hunt24ver-r1-boot3-serial-FRM17.log（决定性事件）、o215-hunt24ver-r1-boot1-serial-halt-other.log（异签名）。

### 30.7 数字表与收尾核验

- boot 计数（本阶段）：val 首跑 1 boot（对照 pass 后人工停，洪水）；val 复跑 2 boot（boot1 净、boot2 事件＋halt 后停轮）；ver 1 轮 3 boot（boot1 异签名 halt、boot2 净、boot3 事件＋halt 后按「抓到即停轮」停轮）。FRM17 事件 2 例新获（累计残腿干净事件 6 例：修复阶段 3 例＋§29 第 4 例＋本阶段 2 例）。
- 对照：F24TEST pass 2/2（me=3、me=2）；DBTEST pass（val/ver 均见）；F23TEST p1pass p2pass。
- store 监视：ver 事件 rel=0（skip=32）；val 事件 rel=2（全为对照自身）。
- 收尾核验（2026-12-05）：源码树 9 项 hash 全符基线（sched 18ed7bcd477b1f44、process d1fa187c3ada2b39、interrupt f1a634b37664433e、isr.S 2e68c2fe65c03af0、cabnd.h ccb00c8064b361b9、idt 72517f0d06f22667、smp.c 2aed56efb0052c26、smp.h 8aa37fc87da330f2、kernel.c 6113ea5e3ae2b50f）；build/BOOTX64.EFI＝fix27（07f59b6d5fc19252）；无残留 QEMU；两轮 state 目录大盘镜像（*.raw/ext2root-*）已清、串口与裁决留档；fix28 仍不封、IST 修复留档不动、守卫 (b) 在位。

## §31 修复阶段二：IST 合并＋帧停泊迁出活栈顶边（2026-12-05）

### 31.1 方案（先行裁定）

**缺陷点复述（§30.6 定案，勿重查）**：IPI31 帧停泊在活 C 栈的活动顶边（帧 rsp＝f+0xB0），嵌套投递＋其处理链（lx_switch_fs／send_ipi／serial 等）自顶边向下压栈扫过停泊帧槽，覆写 13 词；无数据 store 写者（DR 全窗武装命中 0 已证）。守卫 (b) 只封 C 级重入、封不住投递层。修复路线（§30.6.3）：IST 式隔离（阶段一已验、留档）＋帧停泊避开活栈顶边（本阶段）。

**产品停泊模型现状（基线 sched.c 实读）**：sched_common 保存离任线程帧时，权威副本已在 thread_t.saved[]（.bss，非栈内存）；frame_addr 另指定一个「家园」地址供 replay 回写后由 switch_exit 在原址消费——环 3 帧家园＝线程自身栈顶槽，环 0 帧家园＝交付原址（同特权 iretq 不自帧加载 rsp，switch_exit 以 rsp:=frame_addr 起步、恢复后 rsp 恒＝frame_addr+0xB0，故环 0 家园被绑死在交付原址）。家园在整个停泊期暴露于其所在栈的活动：home_sum 哨兵正是为此存在（被扫即 home-corrupt 停机，是 fail-safe 而非免疫）。§30 的受害几何（帧停在活栈顶边、被同栈后续活动自顶边向下扫过）即家园模型的直接后果：帧的消费暂存区与活栈共址。

**停泊/恢复消费点全盘点（逐一迁移或论证）**：

| # | 点 | 现状 | 处置 |
|---|---|---|---|
| P1 | park（sched_common 保存 cur） | saved[] 拷贝＋frame_addr 赋值（环0＝(u64)f、环3＝栈顶槽）＋home_sum 读活家园取和 | saved[] 不变；frame_addr 降为纯出处记录（赋值不变、全部诊断口径不变）；home_sum 改记 saved_sum，不再读活栈家园 |
| P2 | craft_frame／thread_create_frame | frame_addr＝栈顶槽、home_sum 读栈涂装 | frame_addr 出处值不变；home_sum＝saved_sum |
| P3 | replay saved_sum 校验 | 权威副本完整性 | 不变 |
| P4 | replay home_sum 校验 | 读 frame_addr 活字比对，被扫即 home-corrupt halt | 删除（家园不复存在）；完整性由 P6 暂存校验接替 |
| P5 | replay bad-faddr 判据 | frame_addr 须∈自身栈顶槽／自身栈内／lx 栈内 | 改判恢复 rsp 槽（saved[FR_RSP]，即消费 iretq 真正装入的指针）：环0 须∈自身栈内或 lx 栈内（与旧判据同域、施于要害指针）；环3 不判（用户 rsp，旧制家园恒顶槽故从未判过）；stack_base==0（th[0]／UEFI 栈）豁免（同旧制 ok=true）；不合即 bad-rsp halt（现场转储口径同 bad-faddr） |
| P6 | replay 回写＋copy-mismatch 校验 | saved[]→frame_addr 回写、读回比对 rip/rsp | 改：saved[]→park_slot[me] 暂存（每 CPU 专用停泊槽，.bss），校验 frame_sum(暂存)==saved_sum（接替 copy-mismatch 与 home_sum 两职） |
| P7 | switch_exit 消费 | rsp:=frame_addr，pops＋iretq；环0 恢复 rsp＝frame_addr+0xB0 | 环3：switch_exit(park_slot[me]) 原汇编不变（iretq 自帧加载用户 rsp/ss，地址无关）；环0：新增 switch_exit2——GPR 自 park_slot 恢复，iretq 尾（rip/cs/rflags）以纯 asm 写至目标栈 [R-24,R)（R＝saved[FR_RSP]），另 [R-32] 一字作 rcx 草稿，rsp:=R-24 后 iretq，恢复 rsp 恰＝R |
| P8 | sched_ap_start 首帧消费 | 自行回写 idl->frame_addr 后 switch_exit | 走同一暂存＋switch_exit2（idle 帧为环0、rsp＝栈顶） |
| P9 | 在飞派发帧（handler 处理中帧、guard (b) 早退帧） | 位于被中断栈上，handler C 链自当前 rsp 向下生长 | 论证不受影响（不变量 I5）：不迁移 |
| P10 | 诊断读取方（park-offstack、bad-faddr/badf-x 与 idlestate 转储、sw_ring fa、sched_thread_frame_addr→process.c 打印） | 读 frame_addr | 值与口径全不变，不受影响 |

**与 IST 合并的顺序与冲突**：
- IST 增量（patch_fix28.py product：isr.S／idt.c／kernel.c／smp.c）与本阶段增量（patch_fix28b.py：仅 sched.c）文件零重叠，合并顺序任意、无锚点冲突；构建序＝基线→fix28 product→fix28b product→签名槽 marker 法重推导→build#2。
- IST 不变量 I2（IST 向量 handler 永不停泊、永不切换）与停泊迁移正交：IST 栈上从不发生 park/replay，park_slot 与 IST 栈无别名。
- hunt 仪器链锚点与 fix28b 的重叠面：hunt17 [F17SW] 哨兵锚定消费行、hunt14 锚定 switch_exit 汇编——fix28b 不动 switch_exit 汇编本体（只新增 switch_exit2），消费行在 verify 构建中以 hunt 链后文本为锚（fix28b 设 verify 模式，链序：hunt22 链→hunt23→hunt24→fix28 verify→fix28b verify）。

**不变量**：
- I1（IST，既有）：向量 1/2/8/18 投递必走 IST 栈，投递帧永不落活栈。
- I2：park_slot[me] 仅由本 CPU 在 sched_lock 持有且 IF=0 的 replay 段写入与消费；消费以 switch_exit／switch_exit2 终结（不返回），无跨切换残留语义；每用必整 22 字写满，.bss 未清零不影响（从不读未写字，暂存校验兜底）。
- I3（环0 rsp 恒等）：switch_exit2 恢复后 rsp == saved[FR_RSP]，与旧制原址重放的 frame_addr+0xB0 逐字相同（旧恒等式 frame_addr+0xB0＝原交付 rsp 即 saved[FR_RSP] 本身）。
- I4：守卫 (b)、sched_common 保存/挑选语义、saved[] 权威副本，一律不动。
- I5（在飞帧论证）：投递帧位于被中断上下文栈上，其 handler C 链自投递时 rsp 向下生长，构造上够不到帧体（帧恒在当前 rsp 之上）；帧的唯一顶边暴露是尾声 pops 窗口——该窗口 IF=0 且仅 IST 向量可嵌套（I1），无 C 链可扫；guard (b) 早退帧由其自身尾声在 handler 返回后即刻消费，同理。故 P9 不迁移。
- I6：frame_addr 自本阶段起仅作出处/诊断字段，任何消费路径不得再解引用它（实现后 grep 断言：replay 段无对 frame_addr 的内存读/写，仅剩赋值与打印）。

**已知边界（如实记）**：
- switch_exit2 在目标栈 [R-32,R) 写 4 字（尾 3 字＋rcx 草稿 1 字）：纯 asm、IF=0、仅 IST 向量可嵌套、写后立即 iretq 消费，与 §27 对 IST 窗口的论证同级；该 4 字位于恢复上下文自身栈的空闲前沿（即当年硬件投递帧之处），非任何活帧槽。
- 若 saved 副本层面的 rsp 槽已被毒化，P5 判据先行拦截（环0 rsp 出界即 bad-rsp halt 留现场），不再盲目消费。
- 环3 rsp 槽为用户地址，旧制从未校验、本阶段同样不校验（消费经 park_slot 暂存，iretq 自帧加载）。
- .bss 增量：park_slot 8×176B＝1,408B（可忽略；IST 增量约 576KiB 已在 §28.1 记账）。

### 31.2 实现与产品构建（2026-12-05）

- patch_fix28b.py（product 模式，九段全部 assert 落盘）：字段注释、extern＋park_slot 声明、switch_exit2 汇编（新增，不动 switch_exit 本体）、craft home_sum×2、park home_sum、home-corrupt 块删除、bad-faddr→bad-rsp、暂存＋消费分发、sched_ap_start；内建 I6 断言（(u64*){nxt,cur,idl,t}->frame_addr 与 frame_sum(hm) 全灭、park_slot≥5 处、switch_exit2≥4 处）。基线干跑先行通过（pristine-keep 副本：park_slot/switch_exit2 共 15 处、frame_addr 解引用 0）。
- 产品构建 build_fix28s2.sh（仿 build_fix28.sh 纪律：断言树即基线 10/10——含 sched.h e61561dbe5c1d98a——不自 hunt keeps 还原）：基线→fix28 product→fix28b product→build#1→cabnd 工具推导签名槽→cabnd.h 同步→build#2→marker 复核一致。
- **产品 EFI（合并候选）**：build/BOOTX64.EFI.fix28 ＝ sha256 `e33e3650f61ec80101c3290ed47a254c02432b0205c4c3c3916477a5103bfa47`，6,771,712 B；签名槽 CABND fileoff 0x6709c0／FONT 0x670a40（fix28s1 为 0x670bc0/0x670c40，布局因 sched.c 增删再移）。阶段一只产物保留为 BOOTX64.EFI.fix28s1（b6634802abe4a85e，§28.5 原哈希）。
- 纯度：hunt 仪器串族（[DBWATCH] /[F22TEST] /[F17ARM] /[DBTEST] /[F19RING] /[F17SW]/[F17TEST]/[F23/[F24）全缺、bad-faddr/home-corrupt/copy-mismatch 全缺；[SFRAME] bad-rsp、[SFRAME] stage-mismatch、[SFRAME] bad-save、[SFRAME] corrupt-at-replay 在位。
- 纯度口径更正两条（如实记）：①[SWHIT]/[SWHIT-SUM] 为基线树守卫 (b) 自带诊断打印（sched.c 基线 622/662 行），阶段一只产物同样含之——非 hunt 仪器串，不入纯度清单；注：fix27 封版 EFI（07f59b6d，tar 包 KERNEL.EFI 实测）不含 [SWHIT]，系基线树在 fix27 封版后经 hunt 期合并守卫诊断所致的既有树漂移，阶段一已以此树为基线，本阶段沿用同一基线、增量仅 patch_fix28b。②saved_sum 校验的实际串为 [SFRAME] bad-save（非 saved-corrupt），§31.1 P3 口径不变。

### 31.3 复验判据预登记（跑前定，免事后改口径）

- verify 构建＝hunt22 链→hunt23→hunt24→fix28 verify→**fix28b product 模式原样**（实测：九段锚点在 hunt 链后文本上全部命中——hunt 链未改 home-corrupt/bad-faddr/暂存/消费行任一锚点，verify 模式与 product 模式同一补丁，不另设 verify 变体）。
- (a) §27 腿：同 verify 构建内由 DBTEST/F22TEST 正对照覆盖（序言监视点＋#DB 落序言场景），对照 pass 且无毒化 halt 即过。
- (b) 残腿：o215 E4-on ×6 轮（24 boot）。**判据修订（如实记原因）**：FRM17 的比对对象是停泊帧的**栈上家园**（重入时读活家园 vs park 快照）——迁移后家园不再被消费，FRM17 退化为纯探测器：它开火只证明「扫家园的机制仍在」，不再证明消费受害。故 (b) 通过判据＝**24 boot halt 0＋每 boot 有 RESULT 行＋正对照（DBTEST/F17TEST/F24TEST）全 pass＋stage-mismatch 0**；FRM17/F23POISON 家园事件若出现，逐例核签名（须与 §30 家族同型：改字落在 rip/rsp/ss 等槽、值呈 C 链残渣样貌）且其后无 halt——记为「探测器开火、消费免疫」的正面证据，不作失败。若 FRM17 为 0 亦过（以 §28 基率 3 事件/16 boot 估，24 boot 零事件与零 halt 并见时，消费侧免疫由 (a) 对照＋产品口径 o215 另行佐证）。
- verify 构建已知仪器伪影（不作判据）：F17SW 哨兵与 F19 消费日志读活家园，迁移后读到的是陈旧家园字，其 nrip/ss 字段不再代表消费内容——仅 verify 构建存在，产品无此读取（I6）。
- 产品 o215 ×4 在复验两路之后、门禁之前跑（EFI＝BOOTX64.EFI.fix28 合并候选）。

### 31.4 复验首轮卡点：v1 设计错误（环0 rsp 槽无效）→ v2 修正

- **现象**：verify 构建（BOOTX64.EFI.fix28s2ver＝1c36caefcfc377a6）o215 第 1 轮 boot1/boot2 先后 halt：多 CPU 级联 [FAULT]（vec=08 #DF rip＝thread_launch、vec=02、vec=0E rip＝0x2D0B6ECB），无 [FRM17]/F23POISON/[SFRAME]、对照未及运行；串口存档 results/o152-fix28s2ver/o215-fix28s2ver-r1-{boot1,boot2}-serial-df.log。按 §31.3 判据 (b) 红，停轮（runner/QEMU 按活 PID 清净）、不进产品回归与门禁。v1 产品 EFI（e33e3650…）已改名 BOOTX64.EFI.fix28s2v1-rejected 留证，不得封版。
- **根因（v1 设计错误，非机制复发）**：§31.1 I3/P7 假设「环0 恢复 rsp＝saved[FR_RSP]」不成立。isr.S common 桩实测布局：硬件仅在特权级切换时压 rsp/ss，环0 投递帧只有 20 个实字（15 GPR＋vec＋err＋rip/cs/rflags），帧字 20（f+160）恰别名被中断栈的栈顶字（任意数据），并无有效 rsp 槽；旧 switch_exit 的恢复 rsp 是结构量 frame_addr+0xA0（pops 15 字＋跳 vec/err 8 字＋iretq 3 字＝160B），与字 20 无关。v1 switch_exit2 以字 20 为 R 写尾并 iretq，等于拿被中断栈顶的任意字（实测为 0x2D09xxxx 族文本/数据字）当栈指针——craft 帧（ap_start，字 20 由 craft_frame 显式写栈顶）偶合可用，首批派发帧重放即爆。§31.1 中 I3 的「frame_addr+0xB0＝saved[FR_RSP]」恒等式就此作废（0xB0 是整帧跨度，恢复 rsp 是 +0xA0）；§30 的「帧 rsp＝f+0xB0」是其 FRM17 打印字段口径，不适用于消费语义——本阶段误读了它。
- **v2 修正（patch_fix28b.py 已改）**：switch_exit2 改签名 (frame*, u64 R, int me)：R 由调用方传 frame_addr+FRAME_WORDS*8−16（＝+0xA0，与旧 switch_exit 留下的 rsp 逐字相同），汇编自 %rdx 取 R、%r8 取 me 清 sw_inflight；P5 bad-rsp 改判 rspv＝frame_addr+0xA0（环0 须∈自身栈/lx 栈、环3 不判、stack_base==0 豁免，口径同 §31.3 预登记的要害指针原则、指针定义更正）；P7/P8 调用点同步传 R。其余各段（P1–P4、P6、P9、P10、I1/I2/I4/I5/I6）不变。v2 已在基线与 hunt 链后文本双双干跑通过。
- 复验重跑：verify 构建（同 build_fix28s2ver.sh）→ o215 ×6 轮，判据仍按 §31.3。

### §31.5 v2 红灯定案与 v3 修正（2026-12-05 晚）

- **v2 仍红**：verify 构建（09f8a131ab718bb3）o215 第 1 轮 4 boot 全部早期 halt（[FAULT]×4、串口约 10KB、FRM17=0、对照全未跑）；手动单 boot 同签名复现，排除 harness 因素。崩溃签名与 v1 同族：vec=08 #DF（rip＝thread_launch、cr2＝−8、rsp=0）＋vec=0D #GP（rip＝switch_exit2 的 iretq、帧字 16 两次干净读得 0xA5A4）。
- **二分链（全 verify-only）**：变体 A（ap_start 退基线、sched_common 留 v2）仍崩于 sched_common 的 switch_exit2；变体 B（sched_common 退基线、ap_start 留 v2）仍崩于 ap_start 后；变体 M（ap_start 改栈上暂存＋R＝fa−16、尾落 home 下方）AP 启动干净（其后基线 sched_common 在 tid=1 触发 home-corrupt——迁移后 home 本就不再写、属混合体预期产物）；变体 P（两处均栈上暂存＋R＝fa+0xA0）仍崩。对照组（纯 hunt24ver 无 fix28b）同环境干净复现 §30 残腿原签名（FRM17=1、毒化 rip），环境无罪。
- **探针定案**：craft rip 改道 launch_probe（打印入口 rsp）后实测——探针代码被进入但其首次 call 即 #PF：**iretq 进入 crafted 帧时 rsp=0**。QEMU TCG `-d int` 地面真值：AP1 #DF 前序为 #PF（e=0002、CR2=−40、SP 选择子 0000）；BSP #GP e=0xA5A4（＝SS 选择子 0xA5A0|TI 的校验错）。尾回读诊断（switch_exit2 内写尾后回读比对）**全过**——尾三字（rip/cs/rflags）在 iretq 前内存中正确。
- **根因（v2 设计错误之二）**：本内核到达调度器时 **SS 为空选择子**（AP 截获 SS=0000 实证），此状态下 iretq **连 rsp/ss 一并弹栈（五字尾）**，与目标环无关；旧写回路径总把帧字 20/21（FR_RSP/FR_SS）从 saved[] 填进 [R]/[R+8] 故安然无恙。v2 只写三字尾、把 [R]/[R+8] 留作栈涂装/零页：AP 读得 rsp=0（SS=0 侥幸过关）→thread_launch 首 call 压栈 #PF→#DF；BSP 读得 SS＝涂装 0xA5A5…→#GP(0xA5A4)。§31.1/v2 的「环0 帧无 rsp/ss 槽、iretq 只读三字」假设在空 SS 条件下不成立——**消费尾恒按五字写**。
- **v3 修正（patch_fix28b.py 已改，产品同源）**：switch_exit2 尾写扩为五字：[R]=saved[20]、[R+8]=saved[21]，与旧写回落在 [fa,fa+0xB0) 的内存像逐字一致；其余不变。verify 构建＝f95df125d2f0248d。
- **v3 首轮证据**：手动 o215 第 1 boot 串口 35KB＋、[FAULT]=0、[SFRAME] halting=0、[DBTEST] pass、浏览器 b1/b2 导航正常推进（v1/v2 均在约 10KB 处死）。正式复验按 §31.3 以 run-fix28s2ver-step1.sh ×6 轮（24 boot）重跑，判据不变。

### §31.6 复验 (b) 红灯卡点：残腿毒化已达 saved[]（2026-12-05 夜，停轮裁决）

- **复验结果（run-fix28s2ver-step1.sh round 1，verify 构建 f95df125d2f0248d）**：boot1/boot3/boot4 全净（halt=0、frm17=0、dbtestpass=1、stage-mismatch=0）；**boot2 红**：frm17=1、faulthalted=1、fault=23、f19ring=41、diff=13。按 §31.3(b) 预登记判据（24 boot halt 0）**判定红**，round 2 已停（runner/QEMU 按活 PID 清净），不进产品回归与门禁，fix28 不封。
- **boot2 签名（与 §28 阶段一失败同族）**：[FRM17] me=3、n=13、f=0x4D299A0（经典受害帧址族）；[F19RING] seq=3–5 记录同一帧被消费，rip=0x0000000300000040（§28 的 0x0000000400000000 同族毒化值）、ss=0x2D0921B9（apic_id 返回地址）；其后 fa=0x4D29970 的消费 rip=0x2D3696B1（镜像顶边野址）→[FAULT] kernel fault - halted。证据：results/o152-fix28s2ver/o215-fix28s2ver-r1-boot2-serial-{halt,frm17,f19ring,dbwatch,diff}.log，round 1 全计数在 fix28s2ver-runs.log。
- **定性**：v3 的消费路径（环0 switch_exit2／环3 switch_exit）均只消费 saved[] 的暂存副本，F19RING 却记录到毒化 rip 被消费——**毒化在 park 拷贝时已在帧内**（说 (a)：投递落定→park 之间的窗口里，嵌套投递的处理链已扫过该帧，与 §30「帧停在活栈顶边、处理链自顶边压栈」的几何一致，只是时序比 §31.1 假设更早），或说 (b)：仍有绕过 saved[] 的消费路径（如 isr_epilogue 对投递帧的直接回放）未纳入迁移。两说未分，**下阶段第一步须以 park 时刻 home-vs-saved 差分探针钉死**（park 时 home 已毒化→(a)；park 时干净而消费时毒化→(b) 或 saved[] 之后被改）。
- **本阶段净进展**：§31.5 的五字尾根因修正成立——v1/v2 的启动级联崩溃彻底消失，4 boot 中 3 boot 全净且对照全过；IST（阶段一）＋停泊迁移＋五字尾把 §27 腿与「park 后待重放窗口」都关掉，残腿收窄为 park 前窗口／旁路消费一条。产品构建本轮未执行（先被 QEMU 占用挡下、停轮后未再启）；主机树已核回基线（sched 18ed7bcd、kernel 6113ea5e、isr.S 2e68c2fe、idt 72517f0d、smp 2aed56ef、BOOTX64.EFI＝fix27 07f59b6d），无残留 QEMU，round 2 暂存已清。**fix27 仍为现行定版。**
- **下阶段建议（待立项）**：①park 时刻差分探针分 (a)/(b)；②若 (a)：park 提前到投递帧落定即拷贝（sched_tick 入口、任何嵌套处理链之前），或消费前以 park 时刻校验和比对 saved[] 与当时 home 的毒化标记并安全重构；③若 (b)：盘点全部直接消费投递帧的路径（isr_epilogue 等）逐一迁移或论证其帧不可能成为受害帧。
