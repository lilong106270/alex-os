# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-11）

**RF-only 豁免不受影响论证**：豁免在 fl 掩码（0xC28028，RF bit16 不查），窗口项与 fl 正交。正常 E4 帧 rip=E4 注入点（内核文本内、窗口内）、fl=0x10002/0x10006，窗口项通过、fl 豁免通过，继续 recovery→E2 V10 修复链，逐字不变。rip 窗口外＋RF 者按 f59_class 本就是深撕类（分类器已有窗口项），V11 提前在 fault 入口抓获只是把同一深撕判定前移到消费前，处置（杀线程）不变、不新增误杀面：健康 ring0 帧 rip 必为内核文本（窗口内），窗口外 ring0 rip 无合法来源。

**自测扩展（f57_selftest 8→11 例）**：t9 rip=`0x400000000`、cs=0x08、fl=0x10006 → bad=17（定向 boot4 E4 深撕形状，RF 在场亦抓）；t10 rip=`0x1000`、cs=0x08、fl=0x202 → bad=17（val boot2 形状）；t11 rip=`0x400000000`、cs=0x1B、fl=0x246、ss=0x23 → 0（ring3 同值合法，窗口不施加）。既有 8 例不变。

**定向注入新增一类（ab2，verify-only）**：syscall 999 带参 shape（rdi）：0/缺省=既有 z2 形状（cs=0、rip=0x5400000040、fl=0x2D086DA1，bad=18）；1=E4 形态深撕（cs=0x08、rip=0x400000000、fl=0x10006，预期 V11 bad=17＋[F59KILL] site=v11 杀子、父 wait 收尸）。注入点不变（fault_dispatch 首句、V11 前，ring3 #PF＋注册 tid 双门控，E4 真帧与他线程结构性不可撕）。probe234 增子 D（shape=1，P234-WIN-OK/P234-WIN-SURVIVED），PASS 须 RF＋DEEP＋WIN 三组齐。

**门禁沿 §69 预登记（G1–G7），核心 G4/G7**：
- G1 自测全绿：abinj＋abval 每 boot [F52TEST]/[F57TEST]（11 例）/[F59TEST] PASS、FAIL=0。
- G2 定向 RF-only：同 §69（≥2 boot v9/v10 注入修复配对＋存活）。
- G3 定向深撕：同 §69（≥2 boot z2 形状 [F58INJ]＋[F57V11]＋[F59KILL] site=v11＋收尸＋二次打字存活）**且新增窗口类**：≥2 boot 内 [F58INJ] shape=win＋[F57V11] bad=17＋[F59KILL] site=v11 配对、P234-WIN-OK、P234-WIN-SURVIVED=0。
- G4 val 零 CPU halt：abval 1×4 武装 [HLT:F52]=[HLT:F59IDLE]=[HLT:KF]=[WEDGE]=0 四 boot 全零；[F59FIX] 总数 ≥2，不足记 INCONCLUSIVE。
- G5 零误报：处置行同帧检测配对（同 §69 计数口径）。
- G6 串口有界：val <256 KB/boot，注入 <128 KB/boot。
- G7 boot 完成：val 4/4 完成静默死亡 0；注入 4/4 P234-DONE（每 boot 两跑）。

**实施文件（预登记）**：patch_fix28ab1.py（V11 窗口＋自测 11 例，interrupt.c only，verify-only）、patch_fix28ab2.py（999 shape 参数＋win 撕裂形状，process.c only，verify-only）、probe234.c 增子 D、derive_fix28ab_builds.py（abval←aaval+ab1；abinj←aainj+ab1+ab2）、derive_fix28ab_runs.py、qemu_p59_test.py 前缀改 abinj、analyze70.py。发车前实查 QEMU 空闲、工具链、/tmp/p234bin（重编）；独立状态目录；串口先存档 results/ 再清大盘；打字阶段三十六定式（解锁后立即打、pace 0.12）；长跑进度落盘 s41diag/。

### §70.1 实现＋定向轮（2026-12-11 11:0x CST）

**实现（检测侧仅 V11 一处）**：patch_fix28ab1.py 只改 f57_fault_check 与其自测——cs=0x08 时用 f52_win_get 的 o165 窗口查 rip，窗口外 bad=17；ring3 不查窗口；RF 豁免掩码 `0xFFFFFFFFFFC28028` 不变；自测 8→11 例（t9 `0x400000000/0x08/fl=0x10006→17`、t10 `0x1000/0x08/fl=0x202→17`、t11 ring3 同 wild rip→0）。patch_fix28ab2.py 给 syscall 999 加 shape 参数（0=原 z2 深撕，1=E4 形态 cs=0x08/rip=`0x400000000`/fl=0x10006），[F58INJ] 增 shape=deep/win；probe234.c 增子 D，P234-PASS 须 RF＋DEEP＋WIN 三组齐。预验证 val 组合（aa1 interrupt/process＋ab1）与 inj 组合（aa1＋aa2＋ab1＋ab2）均通过；探针重编 /tmp/p234bin 44,856 B，md5 `3d720cd9421648b77f24d7a76edf8b26`。

**构建**：abinj raw `b0485bd72d483f73`、归一化 `9a7be914064a07f3`、6,872,064 B；abval raw `ba166eb256d00ab7`、归一化 `5cfec62ab01036be`、6,868,480 B；双构建成功、树还原基线（归一化只清零主 PE 头 TimeDateStamp）。

**定向轮（abinj 1×4，11:03 发车，RESULT 4/4 P234-PASSx2，INJRUN-RC=0）**：四 boot 串口 53,913/57,492/67,765/56,951 B；每 boot 两跑 P234-PASS/P234-DONE，P234-WIN-OK=2、P234-WIN-SURVIVED=0；[F57V11] bad=17 与 [F59KILL] site=v11 bad=17 每 boot 各 2（boot4 [F58INJ] shape=win 行只落 1 条、串口交错丢行，bad17 处置对与 WIN-OK 均为 2）；[F59FIX]=3/5/4/7、[F59KILL]=4/4/4/4、halt/wedge 全零。窗口类定向行使成立：E4 形态野 rip 在 V11 被抓并走杀线程，不再穿落 KF。

### §70.2 阶段四十一裁决（2026-12-11）：窗口行使成立，门禁 FAIL（G4/G6，val 三 boot 降级）

**val 轮（abval o215 1×4，VALRUN-RC=0，RESULT 8/50 PASS）**：逐 boot [F59FIX]=1/1/9/15（合计 26，≥2）、[F59KILL]=0/0/2/1（合计 3）、[F57V11]=0（自然深撕未在 fault 入口呈窗口外 ring0 rip）；boot1 [WEDGE]=3（rip=`0x2D0814DD` 窗口内、vec=0x30，浏览器 open=False，串口 286,335 B）；boot2 [HLT:KF]=1（fault rip 同为 `0x2D0814DD` 窗口内、cs=0x08，浏览器 open=False）；boot3 [F59KILL] kind=kern×1＋kind=idle×1、[HLT:F59IDLE]=1（串口冻结 24,055 B，浏览器 open=False）；boot4 健康（浏览器 open=True，[F59FIX]=15、[F59KILL]=1 kind=kern）。[HLT:F52]=0 四 boot。

**门禁（analyze70.py，exit 3）**：G1 PASS（abinj＋abval 每 boot 三自测 PASS、testfail=0）；G2 PASS（RF 定向 3 boot 配对）；G3 PASS（深撕 4 boot＋窗口类 4 boot，WIN-OK 齐、SURVIVED=0）；**G4 FAIL**（val boot1 WEDGE=3、boot2 KF=1、boot3 F59IDLE=1；修复总数 26≥2）；G5 PASS（处置行同帧检测配对）；**G6 FAIL**（val boot1 串口 286,335 B＞256 KB，wedge 降级长跑 F52CNT 周期打印累积；注入 ≤67,765 B）；G7 PASS（val 4/4 完成静默死亡 0、注入 4/4 P234-DONE 每 boot 两跑）——阶段四十的 G7 红已消。

**裁决**：V11 窗口检查行使成立且无误杀面扩大证据（定向 8/8 窗口类抓获、val 零 V11 误报、RF 豁免链不变：val 修复 26 次）。本轮红不在窗口：val 三 boot 降级同源于窗口内 rip=`0x2D0814DD` 的 wedge/KF/idle-kill 族——撕裂帧 rip 落窗口内时窗口检查结构性不覆盖，处置在 boot3 亦只能升级 idle halt。去留：ab1 窗口保留为候选（不进产品、不谈封版，fix27 仍定版）；下一候选——窗口内撕裂帧的检测/处置（wedge 族 rip 同址反复出现，先定性该地址与帧来源，再谈检测面）；不跑 o153/产品回归/run-chain。串口存档 results/o152-fix28s7abinj/＋results/o215-fix28s7abval/（备用机）与 s41diag/（本地，md5 与备用机一致）；QEMU 空闲无残留。

## §71 阶段四十二：窗口内撕裂帧 wedge 族定性（rip=0x2D0814DD 同址反复）

### §71.0 定性预登记（2026-12-11；落盘后再动手）

**前提**：阶段四十一裁决（§70.2）——V11 窗口检查行使成立、门禁 FAIL（G4/G6）；val 三 boot 降级同源窗口内 rip=`0x2D0814DD`：boot1 WEDGE=3（vec=0x30）、boot2 KF=1（cs=0x08）、boot3 idle-kill 后 [HLT:F59IDLE]、boot4 健康；[F59FIX]=26、[F59KILL]=3、[HLT:F52]=0。本阶段先定性，**不改检测/处置**（观察打印除外）；不谈封版，fix27 仍定版；不跑 o153/产品回归/run-chain；裸机臂等用户实跑、KVM 门禁串行。

**定性问题清单**：
1. `0x2D0814DD` 是什么：对照内核符号/段布局（abval 构建 map/PE 节表、o165 窗口 [lo,hi) 实际取值）——代码、数据、还是撕裂拼出的野值？窗口为何判它「内」？
2. 该 rip 出现在哪些帧形态：vec、cs、ss、rfl、rsp、fa、CPU（me）、tid；与 [F52DEL]/[F59FIX]/[F59KILL]/[WEDGE]/[HLT:KF] 的时序关系（首现位置、是否先于帧出现于栈转储/其他字段）。
3. 同址反复：同一写者（同一毒值被反复投递/拷贝）还是同一受害槽位（同一 fa/帧槽被反复撕）；跨 boot 同值意味着什么（确定性数据值 vs 随机撕裂拼值）。
4. boot3 idle-kill 升级路径为何只能 halt：kind=idle 的判定、处置对 idle 线程为何无修复/杀选项、[HLT:F59IDLE] 的触发条件与当时帧形态。
5. 处置面缺口：窗口内撕裂帧现有检测（V9/V10/V11/f59_class）为何全漏（逐项核对判定条件），下一候选检测/处置面只建议、待主线拍板。

**证据路线**：优先 s41diag/ 串口存档离线分析＋abval 构建产物（map/节表/符号）对照；不够再补一轮观察模式 val（只加诊断打印、不改检测/处置逻辑），发车前实查 QEMU 空闲、独立状态目录、串口先存档 results/、打字阶段三十六定式、进度落 s42diag/。

### §71.1 离线定性（2026-12-11，s41diag 存档＋abval EFI 反汇编；未补观察轮）

**地址归属：合法代码，非撕裂拼值。** 四 boot [SWIN] 一致：base=`0x2CFD5000`、窗口 [lo=`0x2CFD6000`, hi=`0x2D344000`)。abval EFI 节表：.text RVA `0x1000` 尺寸 `0x36DA07`、.rdata RVA `0x36F000`——窗口恰为 .text 全段（lo=base+0x1000、hi=base+0x36F000）。`0x2D0814DD` 偏移 base+`0xAC4DD`，反汇编逐字：`AC4C0: sub $0x28,%rsp … call f21_note_yield … AC4DB: int $0x30 / AC4DD: add $0x28,%rsp / ret`——即 **thread_yield 的 int 0x30 返回点**（verify 构建带 f21_note_yield 采样调用）。同族 `0x2D0816D1`（boot1 tid3/4、boot2/4 多处）= thread_sleep_ticks 的 `int $0x32` 返回点（AC6CF int32/AC6D1 add/ret），同为合法陷阱返回点。

**帧形态与时序**：boot1 首现于 E4 FAULT 栈转储（栈上返回地址，行 274–275），随后帧 fa=`0x4D29E40`（tid5 保存帧）rip=AC4DD、cs=0x08、ss=0x10、rfl=0x206、rsp=`0x4D29EF0`，vec 在 0x20/0x30/0x31/0x24 间循环，[F35STUB] 同 fa 共 130 行；E4 帧修复（[F59FIX] n=1）后即进入该循环，[WEDGE] streak 100/1000/10000（sw=1、if=0、tgt=0x54、norm=0x13CC/swatt=0x1387 冻结），至日志尾未恢复（F52CNT 周期打印累积 286 KB 即 G6 红源）。boot2 同 fa 同 rip 在 CPU2 反复切换（[F19SW] tgt=5），终局 [FAULT] vec=0x0D、FFRAME rip=`0x2D065A97`（偏移 0x90A97，某函数 ret 指令）、fl=`0x10006`（E4 族签名）、cs=0x08、rsp=`0x4D29848` → [HLT:KF]。boot4 健康且 AC4DD 出现 8 次（含 [F46SAVE] rip=AC4DD 两次）——该 rip 本身无害。

**同址反复：既非同一写者，亦非同一受害槽位。** AC4DD 是所有让出 CPU 的内核线程共享的规范保存 rip（boot1 [WEDGE-TH] tid1/5/7/8/9 同 rip、tid3/4 同 AC6D1 即睡眠者），跨 boot 同值源于确定性加载基址＋同一代码；fa=`0x4D29E40` 跨 boot 同址源于确定性栈分配。§70.2「三 boot 同源 rip=AC4DD」需修正：boot3 全日志 AC4DD 出现 **0 次**。

**boot3 idle-kill 真形**：被杀帧是 E4 帧 fa=`0x4D298A0` 深撕——rip=`0x5500000043`、cs=0、fl=`0x2D0865D1`、rsp=0（V10 检出 bad=0x13），tid=-1（帧不属任何线程）→ f59_kill_current 的 kind=idle 分支按 aa1 设计升级 [HLT:F59IDLE]（patch_fix28aa1.py:136，tid<0 唯一 halt 出口）：深撕不可修复、无线程可杀，处置面内无其他选项，halt 是设计升级而非漏判。

**检测为何全漏**：boot1/2 的帧字逐项合法（rip 窗口内真实代码、cs/ss/fl/rsp 全规范），病理不在帧有效性而在**进展性**——boot1 是 sw_inflight 守卫 (b) 连退活锁（外层 switch 永不完成、嵌套入口全被早退、rip 环恒 AC4DD），boot2 是 fl=0x10006 的 E4 族帧在 ret 处 #GP 落 KF。V9/V10/V11/f59_class 均为帧有效性判定，结构性不覆盖合法帧活锁；窗口检查无可修之处（再收窄窗口必误杀全部 yield/sleep 线程）。

### §71.2 阶段四十二裁决（2026-12-11）：wedge 族定性成立——合法帧活锁＋idle 深撕，非窗口内撕裂

**裁决**：①`0x2D0814DD`=thread_yield int30 返回点、窗口=.text 全段，地址与帧均合法；②同址反复=规范保存 rip＋确定性分配，无写者/受害槽位含义；③boot1=sw_inflight 活锁、boot2=E4 族 fl 帧 #GP→KF、boot3=E4 帧深撕 idle 升级 halt，三者不同源，§70.2 同源表述修正如上；④离线证据足够，未补观察轮（QEMU 实查空闲，未占用）。fix27 仍定版，不谈封版。

**下一候选（只建议、待主线拍板）**，按处置面而非检测面：
1. **进展性处置**：wedge streak 阈值（如 1000）触发强制恢复——清 sw_inflight 并丢弃/重调度嵌套帧（watchdog 仪器已在，只差处置动作）；风险：外层 switch 状态一致性须先论证，建议先观察轮加打印（sw_inflight 置/清点、outer fa/tgt、iret 目标）定罪外层为何不完成，再动处置。
2. **idle 深撕帧丢弃**：tid<0 深撕时不 halt，改为丢弃该帧、CPU 回 idle 重调度（帧属 E4 投递槽而非线程，丢弃语义须与 E4 一次性语义对齐论证）。
3. **KF 的 E4 族识别**：fault_dispatch 对 fl=0x10006 族帧扩展 E4 recovery 识别（现仅认注入点 rip），或 V11 对该族改走丢弃而非 KF。
三者可独立成阶；建议顺序 1 的观察轮先行（活锁是唯一每 boot 可达的降级源，boot1 浏览器全程不可用），2/3 随后。不跑 o153/产品回归/run-chain；裸机臂等用户实跑。

## §72 阶段四十三：sw_inflight 活锁观察轮（定罪外层 switch 为何不完成）

### §72.0 预登记（2026-12-11；落盘后再动手）

**前提（主线已拍板候选 1）**：阶段四十二定性（§71.2）——boot1 降级是 sw_inflight 守卫连退活锁（streak 10000、norm/swatt 冻结、帧 fa=`0x4D29E40` vec 循环、至尾未恢复），唯一每 boot 可达的降级源；boot2 KF（E4 族 fl=`0x10006`）、boot3 idle 深撕 halt 为另外两族，本轮不碰。本阶段只加观察打印定罪外层 switch 为何不完成，**不改检测/处置/守卫逻辑，守卫 (b) sw_inflight 绝不撤**；不谈封版，fix27 仍定版；不跑 o153/产品回归/run-chain；裸机臂等用户实跑、KVM 门禁串行。

**离线已见链（s41diag abval-boot1，观察轮要逐环钉死）**：E4 在 vec=0x30 yield 的 switch 窗口内触发（[F59FIX] site=v10 fa=`0x4D298A0` fl=`0x10006`→`0x6` tid=-1，[E4-REC] me=1 sw=1）；E4-REC 后帧 fa=`0x4D29E40` rip=`0x2D0814DD`（thread_yield 返回点）在 vec 0x31/0x20/0x30/0x24 间循环守卫连退，[WEDGE-MARK] entered=0/cleared=0、[SWSET] 末项 vec30→nxt=0x54。缺口：entered/cleared 标记只在 ring3 的 switch_exit 上，ring0 的 switch_exit2（fix28b 后加）无标记——「外层从未进 consume」与「进了 switch_exit2 但清 sw 未执行」现有证据分不开；外层 seq/fa/tgt、嵌套帧 iret 目标亦无 seq 绑定记录。

**观察打印点清单（ac1，verify-only，只加打印与记录变量）**：
1. **置点记录（不打印）**：sw_inflight 置 1 处 per-CPU seq 自增（f60_seq），记录 outer fa/vec/rip、cur tid、nxt tid、nxt frame_addr、nxt saved rip/cs、live rsp。每次 switch 只写变量，零串口量。
2. **consume 记录（不打印）**：dispatch 前记录 consume seq 与路径（ring3 switch_exit / ring0 switch_exit2）、dst rip/cs、resume R；switch_exit2 asm 补 entered2/cleared2 标记（与 switch_exit 的 entered/cleared 同构，清 sw 前后各一），C 侧在 dispatch 前把期望 seq 写入标记变量，asm 只置位——seq 绑定靠 C 侧预写值与 wedge 时回读比对。
3. **守卫分支入口打印 [F60GUARD]**：streak≤4 或 streak∈{10,100,1000,10000} 时打印 me、outer seq、outer fa/tgt、嵌套 f fa/vec/rip/rsp、live rsp、streak、norm、swatt、entered/cleared/entered2/cleared2。
4. **E4 触发前后打印 [F60E4]**：守卫分支内 e4_fire_gp 前后各一行，me、outer seq、f fa/rip、sw。
5. **守卫分支出口打印 [F60EXIT]**：与入口同触发条件，打印 f fa/rip/rsp/cs/fl——即 epilogue iret 目标帧字（与既有 [F35EPI] 串联判 iret 实际落点）。
6. **[WEDGE] 快照扩展 [F60WEDGE]**：streak 100/1000/10000 时附 outer seq/fa/tgt、consume seq/路径、entered/cleared/entered2/cleared2、cur tid。
7. **正常路径恢复打印 [F60REC]**：normal-path 入口若 streak>0（曾连退后恢复）打印 me、streak、outer seq——活锁自愈样本与永久活锁的分野。
打印预算：[F60GUARD]/[F60EXIT] 每 CPU ≤ 约 16 行，[F60E4] 每 boot ≤2 行，[F60WEDGE] ≤3 行/CPU，[F60REC] 仅恢复时；总增量 <8 KB/boot。

**活锁复现口径**：val 同场景 1×4（acval，abval＋ac1，o215 harness、打字阶段三十六定式、独立状态目录、串口先存档 results/）。活锁样本定义：任一 CPU [WEDGE] streak≥100。4 boot 未复现则加跑一轮 1×4（**加轮上限：总计 2 轮 8 boot**，预登记封顶）；8 boot 仍未复现记 INCONCLUSIVE 并给出复现率估计（0/8 及与阶段四十一 1/4 的合并口径），不无限加轮。样本出现即停加轮（同轮其余 boot 照常跑完取对照）。

**定罪判据（机制链逐环，缺环不予定罪）**：
- 环 A：置点记录 outer seq=S、fa、tgt，sw=1（[F60GUARD]/[F60WEDGE] 回读）。
- 环 B：嵌套守卫入口 outer seq=S，嵌套帧 fa/vec/rip 记录在案；E4 样本另须 [F60E4] 前后同 S、[E4-REC] sw=1。
- 环 C：consume 判定三选一——(i) consume seq≠S 且 entered/entered2 均未置（外层从未进 consume，嵌套 iret 后外层被遗弃）；(ii) entered2 置、cleared2 未置、sw=1（进了 switch_exit2 但清 sw 未执行）；(iii) cleared 置而 sw 又=1 且 seq 已推进、norm/swatt 移动（后一外层重新置位，非同一活锁）。
- 环 D：[F60EXIT] 帧 rip 与 [F35EPI] 落点一致性——iret 目标是外层 tail 还是 yield 返回点（`0x2D0814DD` 同族）。
- 环 E：streak 100→1000→10000 间 norm/swatt 冻结、outer seq 不变、[F60REC] 不出现（永久活锁）；或 [F60REC] 出现则记自愈样本并记录恢复时 streak。
三形态 (i)/(ii)/(iii) 互斥，观察轮只裁定落入哪一形态及逐环证据，不预设结论。

**实施文件（预登记）**：patch_fix28ac1.py（sched.c only，verify-only 观察打印）、derive_fix28ac_build.py（acval←abval＋ac1 步）、derive_fix28ac_run.py（run-fix28s7acval-step1.sh←abval 步、计数行加 f60*）、analyze72.py（逐 boot 活锁/环证据计数）。发车前实查 QEMU 空闲、工具链自检；进度落 s43diag/；串口存档 results/o152-fix28s7acval/＋s43diag/；裁决后清大盘。

**裁决产出**：§72.x 活锁机制定罪结论＋强制恢复设计建议（streak 阈值、清 sw_inflight＋丢弃/重调度嵌套帧的安全性论证要点，只建议待主线拍板）；同步备用机。

### §72.1 实现＋两轮 val（2026-12-11）

**实现**：patch_fix28ac1.py（sched.c only，verify-only）——置点 seq/outer 记录、consume seq/path 记录、switch_exit2 entered2/cleared2 asm 标记、[F60GUARD]/[F60EXIT]（streak≤4 或 10/100/1000/10000）、[F60E4] pre/post、[F60WEDGE]、[F60REC]。一处口径微调：[F60REC] 触发 streak≥10（预登记 streak>0 会被正常窗口命中后的恢复刷屏）。锚点先以探针构建捕获 abval 最终 sched.c 原文逐个 assert 后落补丁。acval EFI raw `5984fd126f7e21c3`、6,871,040 B，[F60*] 字符串断言全过，树还原基线。

**val 两轮（acval o215 1×4×2，analyze72.py）**：r1 RESULT 0/47、r2 RESULT 1/47；**8 boot 活锁样本 0**（[WEDGE]=0、maxstreak=0 全 boot）。逐 boot 降级全为另外两族：[HLT:KF] 4（r1b1/r1b3/r2b1/r2b2）、[HLT:F59IDLE] 4（r1b2/r1b4/r2b3/r2b4），浏览器 8/8 open=False。[F60GUARD]=1/boot（r2b4=0）、[F60EXIT]=1（r2b2/r2b4=0，串口交错）、[F60E4]=2（r2b2=1、r2b4=0）、[E4-REC]=6/8、[F59FIX] 合计 11、[F59KILL] 合计 5、[HLT:F52]=0。守卫分支每 boot 只进 1 次（即 E4 窗口命中本身，streak=1 后无 streak 2/3/4 打印）——外层 switch 8/8 完成 consume、sw 正常清除，活锁的必要条件（外层不完成）本轮零出现。串口存档 results/o152-fix28s7acval/（备用机）＋s43diag/（本地）；QEMU 空闲无残留。

### §72.2 阶段四十三裁决（2026-12-11）：INCONCLUSIVE——8 boot 零活锁样本，频率口径修正

**裁决**：预登记加轮上限（2 轮 8 boot）已用满，活锁未复现，记 **INCONCLUSIVE**，不事后加轮。复现率估计：本轮 0/8（95% 上界约 31%）；与阶段四十一 1/4 合并 1/12（约 8%/boot）。§71.2「活锁是唯一每 boot 可达的降级源」频率表述修正：本轮 8/8 boot 降级全部来自 KF（4）与 idle 深撕（4）两族，活锁显著更稀有；三族同为 E4 窗口后遗症的不同落点，外层完成与否是分水岭（完成→KF/idle 族，不完成→活锁族，此为形态推断、待样本钉死）。ac1 观察仪器保留为候选（打印有界、零逻辑改动，后续 val 轮可常带，样本出现即自动留链）；fix27 仍定版，不谈封版。

**强制恢复设计建议（只建议、待主线拍板；无样本不实施）**：
1. 触发：守卫分支 streak 阈值——verify 先 1000（与既有 [WEDGE] 打印点对齐、零误触发面：正常窗口命中 streak 恒 1–2，窗口本身是 unlock→iretq 的微秒级区间），产品化再议 100。
2. 动作形态（在守卫分支内执行，楔死 CPU 上唯一活上下文）：清 sw_inflight[me]＋streak 清零后照常 return，下一中断入口走 normal path 重新调度；不强行续跑外层 consume（park_slot 暂存帧与外层栈上下文完整性无样本证明，续跑风险高于重调度）。
3. 安全性论证要点（实施前逐项须证）：①cur_cpu[me] 现为从未运行的 outer tgt，恢复时须把 tgt 状态退回 runnable 且防双跑（on_cpu/state 字段一致性）；②让出线程（outer ocur）的 saved[] 已 park、其帧 fa 仍为后续入口帧，重调度不得丢弃；③sched_lock 在窗口前已 unlock，恢复动作不持锁、与 normal path 取锁无竞态；④park_slot[me] 暂存的 tgt 帧在恢复后被下一次 staging 覆盖前无消费者；⑤清 sw 后首个 normal entry 的 cur 判定（cur-mismatch 哨兵）不误报。
4. 优先级建议：KF/idle 两族本轮 8/8 命中，处置面收益远高于活锁强制恢复——建议主线先排 §71.2 候选 2（idle 深撕帧丢弃）与候选 3（KF 的 E4 族识别），活锁强制恢复待 ac1 仪器在后续轮次抓到样本、环 C 形态（i)/(ii)/(iii) 定罪后再实施。

## §73 阶段四十四：idle 深撕丢弃＋KF E4 识别（候选 2＋3 合并）

### §73.0 设计预登记（2026-12-11；落盘后再动手）

**前提（主线已拍板候选 2＋3）**：阶段四十三 INCONCLUSIVE（§72.2）——活锁 8 boot 零样本（合并约 8%/boot），KF/idle 两族 8/8 boot 命中、浏览器 8/8 降级。活锁强制恢复待样本，本阶段不做；ac1 观察仪器保留在 val 轮顺带抓活锁样本（打印有界）。不改阶段三十修复与 V9/V10 检测；守卫 (b) sw_inflight 绝不撤；不谈封版，fix27 仍定版；不跑 o153/产品回归/run-chain；裸机臂用户暂缓勿催。

**样本签名（s43diag 逐字）**：两族终局帧均为 tid=-1（AP idle_ctx 上下文）。
- idle 深撕：V11 bad=0x11，rip=`FF0000002D063A97`、cs=2、fl=`0x2D0612CC`、rsp=`0x4D29838`（r1b2），aa1 处置落 [HLT:F59IDLE]。
- KF：E4 恢复后 V10 修复 fl `0x10006`→`0x6`（tid=-1），随后第二 #GP vec=0x0D、rip=`0x2D063A97`（ret）、cs=0x08、fl=`0x10002`（RF＋bit1、IF=0）、err=0、tid=-1（r1b1/r1b3/r2b1 同形）。V11 对 RF-only 豁免放行，fault_dispatch 中 e4_inj 识别失败（armed 已清、rip≠e4_gp_site），落 [HLT:KF]。

**候选 3 路线二选一：选丢弃，不扩 e4_inj 识别、V11 不动**。理由：①扩识别的 recovery 动作是 rip+=3（跳过 e4_gp_site 的 3 字节 load），KF 终局 rip 是 ret，+3 落指令中间，无语义；②V11 改丢弃须先让 V11 对 RF-only 不豁免，与 E4 恢复链（RF-only 帧须进 recovery＋V10 修复）冲突；③KF 尾丢弃只在 halt 前最后一刻、签名最窄，误伤面最小。

**处置设计（ad1，verify-only）**：
1. **丢弃原语 `f61_idle_discard(f, site)`（sched.c）**：仅当 cur==&idle_ctx[me] 且该 CPU idle_fn 已登记（sched_ap_start 时存 per-CPU 指针）才成立，否则返回 0、调用方走原 halt。成立时把活帧 f、cur->saved[]、cur->park_tmp[] 三处一并重写为 craft_frame 同构的干净 idle 启动帧（零字＋r13=me、r12=idle_fn、rip=thread_launch、cs=0x08、fl=0x202、rsp=idle 栈顶、ss=0x10），重算 saved_sum/home_sum，cur state=1/on_cpu=me/reap_pending=false。打印 [F61DISCARD] site/me/n（cap 64/boot，计数不限）。丢弃上限 1024/boot，超限 [HLT:F61CAP] halt（防丢弃风暴，且计入 G4 红灯，不许靠换标签过门）。
2. **候选 2 落点**：`f59_kill_current` tid<0 分支改先试丢弃、成功即 return（V9/V10 调用方忽略 dispose 返回值，epilogue iretq 进干净 idle 启动帧；V11 调用方见下）。丢弃失败才原 [HLT:F59IDLE]。
3. **V11 落点**：fault_dispatch 首句 V11 钩子改：bad 且 tid<0 时先 f61 丢弃、成功直接 return（不进 fault 体）；tid>=0 或丢弃失败走原 f59_kill_current。V11 检测（f57_fault_check）一字不动。
4. **候选 3 落点**：fault_dispatch KF 尾、halt 前加签名判定 `f61_kf_sig(f)`：tid<0 && vec==13 && cs==0x08 && (fl&RF) && !(fl&IF) && err==0。命中则丢弃＋return；不命中原 halt。签名论证：正常 idle 循环 fl=0x202（IF=1、无 RF），RF 只由 E4 撕裂链带入 idle；IF=0 是 E4 帧 fl 家族（0x6/0x10002/0x10006）恒定特征。真 handler bug 在 idle 中断上下文 fault 且恰带 RF＋IF=0 的概率可忽略，且后果有界（丢弃回 idle、其余 CPU 活、计数留痕），严格优于 halt。
5. **E4 一次性语义对齐**：丢弃不重武装 e4_gp_armed、不重放 E4 帧、不续跑被撕上下文；被丢帧属投递槽/idle 上下文，无线程状态（idle 循环除心跳外无状态，重启 idle_fn 心跳续增）。saved/park_tmp 三处同写防撕裂副本经 switch replay 复活（aa1 同 fa replay 教训）。sw_inflight 不触碰：样本中外层 switch 均已完成（§72.1 sw 正常清除 8/8）；若丢弃发生在 sw 窗口内，后续守卫连退由 ac1 仪器留链、归活锁族，不在本阶段处置面。
6. **误杀面**：丢弃只发生在 tid<0（无用户/内核线程可杀的上下文，原处置本就是 halt 整 CPU）；tid>=0 路径逐字不变。BSP home th[0]（tid=0）不进丢弃。

**定向注入（ad2，verify-only，syscall 997）**：probe 子进程 arm shape 后，注入分两步——gate_push 在 idle 上下文（tid<0、vec 0x20/0x31）把投递帧改道 e4_gp_site（rax=DEAD 族、cs=0x08、fl=0x202 干净帧过 V9/V10）制造 idle #GP；fault_dispatch 头（V11 前）按 shape 落撕：shape=1 idle 深撕（cs=0、rip=0x5500000043、fl=0x2D0612CC，s43 样本形）须 V11 bad＋[F61DISCARD] site=v11；shape=2 E4-KF（cs=0x08、rip=fault_dispatch、fl=0x10002、err=0）须 V11 豁免放行＋KF 尾 [F61DISCARD] site=kf。两类均须零 HLT、probe 父进程存活打印 P235 标记。probe235 新探针（父 arm 两类、sleep 等待、存活即 OK），harness 派生自 p59。

**构建/运行**：adinj←abinj＋ad1＋ad2；adval←acval＋ad1（ac1 仪器保留）。独立状态目录、串口先存档 results/、打字阶段三十六定式、发车前实查 QEMU 空闲、进度落 s44diag/、裁决后清大盘。

**门禁（沿 §69/§70 G1–G7，G3/G4 按本阶段改）**：
- G1 自测：F52/F57/F59 TEST PASS 每 boot、零 FAIL（inj＋val）。
- G2 RF 定向：≥2 inj boot 双 site 注入＋修复＋存活（沿 §70）。
- G3 深撕＋新两类定向：deep/win 沿 §70（≥2 boot）；idle 深撕与 E4-KF 各 ≥2 inj boot 注入＋[F61DISCARD] 对应 site＋probe 存活＋零 HLT。
- G4 val 核心：零 [HLT:KF]/[HLT:F59IDLE]/[HLT:F52]/[HLT:F61CAP]/[WEDGE]，修复总数 ≥2；浏览器 open 数逐 boot 记录（不设门槛、裁决报告）。
- G5 处置配对：fix＋kill＋discard ≤ 检测计数（F52DEL＋F52V10＋F57V11）＋KF 签名丢弃数（site=kf 无检测行，单独加回）。
- G6 串口有界：inj <128 KB/boot、val <256 KB/boot。
- G7 完成：val 4/4 READY；inj 每 boot probe 两跑 DONE。
