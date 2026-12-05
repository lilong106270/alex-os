# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-05）

- I3：#PF/#GP 帧继续停泊线程栈、IRQ 帧继续走当前栈——调度器帧模型零改动。
- I4：守卫 (b) 不动；基线 E4 识别 machinery 不动；任何 hunt 诊断仪器不进产品构建。

**为何不选 (c)（序言重入保护/帧去重叠）**：桩被进入时硬件帧已被 CPU 压在受害栈上，桩内切栈之前的第一批 push 仍在受害栈上，嵌套投递落在切栈完成前的窗口内通道依旧；帧地址由投递时 rsp 决定、无「拉开帧距」的构造手段。(c) 只能缩窗、不能断链。仅 (a) 在投递时刻切栈，按构造断链；且对 §27.5 未定的无仪器嵌套源同样成立——源无论是谁，只要经 1/2/8/18 任一向量投递即被隔离；若源是掩码 IRQ 则 IF=0 本就不可嵌套；若源是序言内 #PF（栈页未映射），其投递失败升级的 #DF 现落 IST3 成刻意记录 halt，不再静默三重故障。

**已知边界（如实记）**：同向量在自身 handler 活动期重入 IST 会重置栈顶覆写活帧——靠 I2 的 handler 纪律排除（产品 1/2 无 handler、8/18 终局 halt）；AP 在 ap_gdt_install 完成前（trampoline 期）无 TSS，NMI 在该窗口投递仍无门可入——该窗口内 LAPIC 未初始化、本内核从不发 NMI IPI、hypervisor 注入属操作员动作，接受并记档。.bss 增量：BSP 64KiB＋AP 4×16KiB×8＝512KiB，合计约 576KiB。

### 28.2 实现（产品树，patch_fix28.py product 模式，逐段 assert 落盘＋grep 验证）
- isr.S：新增 `QE 8`、`Q 1`、`Q 2`、`Q 18` 桩（基线 2e68c2fe65c03af0 → 06567334e1060036）。
- idt.c：新增 `sg_ist()`；`idt_exception_gates()` 增 sg_ist(1,isr1,1)/sg_ist(2,isr2,2)/sg_ist(8,isr8,3)/sg_ist(18,isr18,4)（72517f0d06f22667 → fdab9e7f319969b7）。
- kernel.c：BSP 新增 ist_stack[4][16KiB]，gdt_install 内置 tss.ist1–ist4；注册链增 interrupt_register(8/18, fault_dispatch)（基线 6113ea5e3ae2b50f → 339051603bed6dc7）。
- smp.c：AP 新增 ap_ist_stack[8][4][16KiB]，ap_gdt_install 内置 per-CPU ist1–ist4（2aed56efb0052c26 → 01a04fe0237db83b）。守卫 (b) 未动（grep sw_inflight 在位）；sched/process/interrupt/smp.h 零改动。
- 产品 EFI：`BOOTX64.EFI.fix28` sha256 前缀 `b6634802abe4a85e`、6,772,224 B（fix27 6,766,592 B，+5,632）；签名槽 marker 法重推导 CABND fileoff 0x670bc0／FONT 0x670c40，build#2 复核未移动；cabnd.h 同步后 2d531959ffaf7c32。产品纯度：[DBWATCH]/[F22TEST]/[F17ARM]/[DBTEST]/[F19RING] 五串全缺 ✓。修复后文件另存 *.fix28-final、基线另存 *.fix28-pristine-keep。
- 复验构建：hunt22 仪器链（build_hunt22.sh 同款补丁序、全断言通过）＋patch_fix28.py verify 模式（hunt13 已加 Q 1 桩与 sg(1,isr1) 门，verify 模式将其门改 sg_ist 并补 2/8/18）→ `BOOTX64.EFI.fix28ver` sha256 前缀 `355b2da589ca15a6`、6,792,192 B；签名槽 CABND 0x6759c0／FONT 0x675a40；仪器串全在。构建毕树已还原基线＋fix27 EFI。

### 28.3 复验（进行中）
- **IST 啮合实证（正面）**：R1 boot3 的 [EPI] 记录 vec=1、f=0x3AD9B990——#DB 帧落在 IST 栈区（0x3AD9…），与开关栈（0x46B…/0x4D29…）完全分离，frsp=0x46B4960 指回被中断上下文；该 boot 健康。且全部复验 boot 的 F19 环中 src=9/10（dbwatch 进/出记录）为 0——其 fa 已离开 F17 窗口过滤范围（hunt22 时在环内），与 IST 啮合一致。DBTEST 正对照 4/4 pass（DR 监视点 machinery 活性在位）。
- **R1（RESULT 21/53）**：boot1、boot2 各 1 次家族 halt（faulthalted=1、fault=23、diff=13、frm17=1）；boot3、boot4 健康（diff=0、faulthalted=0）。boot1 证据：[FRM17] f=0x4D299B0、n=13 词被改、inrsp=0x4D29A60、live=0x4D29630；[DBWATCH] 对 f17a ss 槽（0x4D29A58）的写触发 4 次、均判 benign（写者是同栈上另一帧的序言 push）；故障环 seq3 记录 fa=0x4D299B0 的 src=5 出口帧 rip=0x0000000400000000、ss=0x2D09C1B9（＝apic_id 返回地址，[SWIN] base 换算 VMA 0x1400881B9，与第 15 阶段写者值同值）、tgt 同值；其后 vec=0D rip=0x2D370781 halt。
- ** interim 裁决**：IST 按设计啮合并消除了「#DB 投递帧覆写」这一腿；但毒帧事件在 R1 仍以 2/4 boot 复现（DIFF/FRM17 阳性、ss 被写、写者为同栈帧构造流）——§27 机制不完整：通道另有腿（同栈帧构造对活帧/停泊帧的覆写，与 #DB 投递无关）。复验判据「x4 轮零该通道 halt」已被 R1 证伪；余下 R2–R4 照跑取全样本后再终裁，**fix28 不封**已定。

### 28.3（续完）全轮结果
| 轮次 | RESULT | boot 结果 |
|---|---|---|
| R1 | 21/53 | boot1 **HALT**、boot2 **HALT**（均 diff=13、frm17=1、faulthalted=1、fault=23）；boot3/4 健康 |
| R2 | 23/59 | 4/4 健康（diff=0、frm17=0、fault=11） |
| R3 | 23/59 | 4/4 健康（同上） |
| R4 | 无 RESULT（boot4 halt 后串口停滞 15 分钟，按协议杀 QEMU＋harness，runner STOP-RULE 收束） | boot1–3 健康；boot4 **HALT**（diff=13、frm17=1、faulthalted=1、fault=23） |
- 合计 16 boot：halt 3（R1b1、R1b2、R4b4），三例签名逐字相同且地址确定性复现（受害帧 fa=0x4D299B0、FRM17 n=13、ss/tgt=0x2D09C1B9＝apic_id 返回地址、rip 槽=0x0000000400000000、致命 #GP rip=0x2D370781、交付帧 fa=0x4D29980）；DBTEST pass 16/16；健康 boot 的 [DBWATCH] 活动照常（监视点武装、#DB 经 IST 正常处理）。证据归档：主机 results/o152-fix28ver/（含 r1b1/r1b2/r4b4 的 halt/diff/frm17 串口）。

### 28.4 门禁与封版：未执行（前置复验未过）
- 复验判据「x4 轮零该通道 halt」被 3 例 halt 证伪。按纪律：复验不过 → 不跑产品 o215 x4 回归、不跑 run-chain 门禁、**不封 fix28**。fix27 仍为现行定版。

### 28.5 裁决与收尾核验
- **裁决：修复不完整，fix28 不封。** IST 方案按 §28.1 设计完整落地且实证啮合——#DB 投递帧已迁 IST 栈（[EPI] f=0x3AD9B990），§27 定案的「同栈嵌套投递覆写在建帧」这一腿被结构性关闭（R2/R3 共 8 boot 在监视点全程武装下零 DIFF/零 FRM17）。但毒帧家族在 IST 之外仍以 3/16 复现，且 FRM17 证明写发生时 #DB 帧不在受害栈上——**通道另有腿：开关栈上帧区构造性重叠**（另一在飞上下文的帧构造流写穿活帧槽，写者指纹＝apic_id 返回地址、指向切换路径自身的 C 调用链），与异常投递无关。§27 机制据此收窄：其证明的是仪器武装场景下的序言窗口投递重叠；无仪器/与投递无关的帧区重叠腿独立存在，即第 15 阶段 rip=0x1000 家族「E4 帧干净、故障栈含 apic_id+0x9」签名的同源解释候选。
- 处置：产品树已还原 fix27 基线（9 文件 hash 全符：§27.6 八项＋kernel.c 6113ea5e3ae2b50f）；build/BOOTX64.EFI＝fix27（07f59b6d5fc19252…全哈希核对 ✓）；主机无残留 QEMU ✓；各轮 state 目录大盘镜像已清（仅剩 serial/vars）✓。IST 修复全套留档待与残腿修复合并后再封：patch_fix28.py、build_fix28.sh、build_fix28ver.sh、run-fix28ver-step1.sh、BOOTX64.EFI.fix28（全 sha256 b6634802abe4a85eb39b3a622489e593dcf692bf5567bbe7219831c1c43b4c21）、BOOTX64.EFI.fix28ver（355b2da589ca15a6ca8e67d02f3923dc325fe3551ca6d094efa9f7c0b7116049）、src/*.fix28-final 与 *.fix28-pristine-keep。
- 下一步建议（留待主线立项）：hunt 转向开关栈帧区分配本身——FRM17 增打被改词索引＋记录「谁在活帧区内构造帧」（sched_common 切换栈用法），利用三例 halt 的确定性布局（同负载点复现）低成本抓现行。

## §29 第 23 阶段（残腿：帧构造写穿者）——桩构造通道证伪（2026-12-05）

### 29.1 仪器（patch_o152hunt23.py v8，叠 hunt22 链＋fix28 verify 模式，IST 在位）
- [FRM17-MAP]：FRM17 触发时增打被改词索引清单＋各自新值（mid 值）。
- F23 构造日志：f22_note_stub（src=8、帧已完整）追加全局 128 项环 {gseq,cpu,vec,fa,全 22 词}；IPI31 in-snapshot 处记 f23_mark[me]；FRM17 时 f23_scan 对快照后构造按移位索引比对被改词（best≥4 打 [F23HIT]）。
- 通用重入比对（f23_midcheck）：FRM17 的「首个重入拍快照、后续重入比对」推广到所有向量（IPI31 帧仍归 FRM17 独占）；≥5 词变打 [F23POISON] mid＋[F23MAP]＋scan。
- [DBWATCH] 增 val= 字段（被监视 ss 槽写后当前值；本阶段唯一事件里该行被串口撕裂、不可读，记仪器债）。
- 构建：val（selftest 武装）BOOTX64.EFI.hunt23vale4＝ecee350f38bea925（6,800,896B）；主验证 BOOTX64.EFI.hunt23ver＝bd63bedd35b19f26（同尺寸）。

### 29.2 正面对照（先行，完成）
- 设计迭代四轮，均留档（results/o152-hunt23val/）：v1 配对前提（0<|delta|≤0xB0 的异落点对）被环数据证伪（窗口内每 CPU 构造落点几乎恒一：cpu0 0x4D29E40／cpu1 0x4D29980）；v2 同落点配对选到两笔逐字相同的定时器帧（写穿零变化、对照真空）；v3 按变化词数择优仍无 ≥8 的天然配对（各 boot 实测 nat 最高 3–7）；v4 改植入合成写者条目但 live 构造移位方向写反（scan 的 bseq/bfa/bsh 全对、匹配 0——反证选择与窗口无误）。
- v5 定版对照：受害者取真实日志帧（其后 ≥8 笔真实构造作干扰项），植入写者置于历史嵌套落差 +0x30、携带伪造相异词，经同一 f23_scan 必须按 gseq 准确挑出且解释全部被改词（p1），另以合成移位候选走同一 f23_match 验移位算术（p2）。结果：v5 val boot2 p1pass/p2pass（nch=16、best=16、nch2=11、m2=11）；v6/v7/v8 各 val 轮复验，v8 轮 4/4 boot 全 p1pass/p2pass（nch 恒 16、best 恒 16）。**关联器效度成立**：若写穿者是日志中的桩构造，scan 必能指认（解释全部被改词）。

### 29.3 两条被证伪的仪器路线（如实记账）
- 消费点构造基线比对（v6/v7 的 epi/swx/dsp 三钩子）：v6 在单个定时器落点假阳性 15,234 次；v7 加 vec 判别后仍在落点 0x48BCED0 假阳性 epi 24,386＋swx 987。定性：开关栈落点上，调度器恢复路径把被恢复线程的保存上下文（自指针、代码地址、0xFEE00300 等）合法写回帧区——**构造时刻基线对一切充当切换载体的帧不成立，与向量无关**。v8 已删除三钩子，只留重入基线（FRM17＋通用 midcheck，后者在健康 boot 全程静默、val v8 轮 f23poi=0/4 boot）。
- v7 风暴 boot（val boot1）另有一例真 FRM17 事件：scan 已跑（scanned=13、bov=14），但 25K 行假阳性打印把串口撕裂到字段级不可读，best 不可裁——记为不可读的第二数据点（bov 只计重叠、不计匹配，与 29.4 的干净事件不矛盾）。

### 29.4 正轮干净复现与裁决（r3-boot2）
- 主轮（hunt23ver x4 计划）实跑 10 boot（R1 4/4、R2 4/4、R3 2/4）后停轮收证据：R3-boot2 命中第 4 例残腿事件（§28 三例之后），签名同族：cpu2、base=0x4D29790（[F17SNAP] e4f=0x4D294F0）、受害帧 f=0x4D29980＝base+0x1F0、FRM17 n=13、idx17=0x0000000400000000、idx15=idx21=0x2D0941B9（按本 boot [SWIN] base=0x2D00C000 换算 VMA 0x1400881B9＝apic_id 返回地址，与 §28 逐字相同）；受害帧经 src=5→1→3（dispatch 出口→epilogue）被消费（[F19RING] cpu2 seq3–5 逐字在档），其后 #GP 交付帧 fa=0x4D29950、[FAULT] rip=0x2D36A881 → halt。
- [FRM17-MAP] 13 词全表：idx7=0x2D1EC6D9、idx8=0x340003F800000020、idx9=0x2D00D3E8、idx11=0xC000010000004031、idx12=0x408138、idx13=0x2D080568、idx14=0xAE1505DC、idx15=0x2D0941B9、idx17=0x400000000、idx18=0x408138、idx19=0x2D0AD9F3、idx20=6、idx21=0x2D0941B9。VMA 换算（base 0x2D00C000）：idx7→0x1401E06D9、idx9→0x1400013E8、idx13→0x140074568、idx19→0x14009D9F3（树内 map 为 2026-11-14/15 旧文件、现行 build.py 不再产 map，四值符号未解析，如实记 VMA）。
- **[F23SCAN] frm：scanned=17、best=0、bov=0**——毒化窗（in-snapshot→mid 比对）内记录的 17 笔桩构造，没有任何一笔的词与任一被改词吻合（植入对照证明 scan 有能力全解释真构造写穿）。**裁决：桩帧构造写穿通道就本事件证伪。** 覆写镜像不是中断帧（无合法 vec/cs/ss 结构）、也不是任何已记录构造的内容；它是一段内核 C 栈样貌的字节（多个 .text 返回地址、apic_id 返回地址在 idx15/idx21 两槽以 48B 间距重复出现、无帧结构）——写者是毒化窗内在开关栈上活动的 **C 调用深度**（其 rsp 扫过活帧槽），不是桩的 push 序列。具体 C 路径未定（四个 VMA 未解析＋[DBWATCH] val= 撕裂不可读），留待下一阶段：候选方向＝在 mid 比对点增打覆写镜像与 f23 日志之外的 C 栈证据（如比对点回溯外层调用链栈内容、或对受害帧槽改用「值模式」监视——出现 C 返回地址模式即打点）。
- 通用 midcheck 本事件未触发（受害帧是 IPI31 帧、按设计归 FRM17 独占，比对已由 FRM17 完成）。

### 29.5 数字表
| 批次 | 构建 | boot 数 | 结果 |
|---|---|---|---|
| val v1–v4（对照迭代） | 各版 vale4 | 4+1+1+1（均中途停） | 对照前提逐版证伪/修正，证据串口全归档 |
| val v5 | f912…→4da4…系 | boot1 真 halt（族内复现、非 FRM17 路径、仪器未及武装）；boot2 对照 p1pass/p2pass |
| val v6 | 40939e72fb73d039 | boot1 | 对照 pass；消费比对风暴 15,234（单落点） |
| val v7 | 7b881d8dedb0861a | boot1 | 对照 pass；风暴 epi 24,386＋swx 987；同 boot 真 FRM17 一例（scan 不可读） |
| val v8（定版仪器） | ecee350f38bea925 | 4 | 对照 4/4 p1pass/p2pass；f23poi=0；frm17=0；halt=0；RESULT 23/59（harness 功能分、非仪器判据） |
| 主轮 v8 | bd63bedd35b19f26 | 10（R1 4＋R2 4＋R3 2） | R3-boot2：FRM17 n=13＋halt 1 例（scan best=0 通道证伪）；其余 9 boot 全干净（frm17=0、f23poi=0、halt=0）；R1/R2 RESULT 见 runs 日志 |

### 29.6 收尾核验
- 源码树回基线：9 文件 hash 全符（§20.8 八项＋kernel.c 6113ea5e3ae2b50f）；build/BOOTX64.EFI＝fix27（07f59b6d5fc19252）✓；主机无残留 QEMU ✓；各轮 state 大盘镜像已清（state 目录 ≤2.3MB、仅剩 serial/vars/日志）✓；IST 留档（patch_fix28.py、BOOTX64.EFI.fix28/fix28ver、src/*.fix28-*）未动 ✓。
- 证据归档：主机 results/o152-hunt23ver/（o215-hunt23ver-r3-boot2-serial-frm17.log＝本阶段定案串口、o152-hunt23ver-runs.log、R1/R2 各 boot dbwatch 归档串口）与 results/o152-hunt23val/（v1–v7 对照迭代串口 6 份＋v6 风暴串口）。
- 阶段结论：**第 23 阶段收官——任务所指「帧构造写穿」通道（桩构造流）经验证效的关联器＋一例干净复现证伪；残腿写者收窄为开关栈上的 C 调用活动，定案其性质、未定其具体路径。fix28 仍不封、守卫 (b) 未动。**

## §30 o152 hunt 第 24 阶段裁决（2026-12-05）——值模式/store 监视证伪「C store 覆写」说；残腿定性为同栈嵌套投递的 C 残渣变体；停泊模型缺陷点＝帧停在活栈活动顶边

### 30.1 任务 1：四址解析与 13 词逐词符号表（hunt23 map 定案）

方法：relink_map23.py 对 hunt23ver 构建 #2 的 264 个 .obj 同集重链＋/MAP，header-masked sha256 与 BOOTX64.EFI.hunt23ver（bd63bedd35b19f26）逐字相同，map 落 build/BOOTX64.map.o152hunt23（13,964 符号）；apic_id VMA 交叉校验 0x1400881B0（返回地址 0x1400881B9）通过。§29.4 的四个未解析 VMA 与 r3-boot2 事件 13 词全表（[SWIN] base=0x2D00C000）定案如下：

| idx | 覆写值（runtime） | VMA | 符号（hunt23 map） | 性质 |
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
